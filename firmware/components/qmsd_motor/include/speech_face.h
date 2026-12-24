#pragma once
#include "dialogue_face.h"
#include "mouth_rhythm.h"

// Follow the delayed eye timeline. No audio callbacks
// or per-syllable servo commands. Times are wrap-safe milliseconds.
typedef struct {
    uint32_t start, last_voice, last_gesture, glance_at;
    uint16_t anchor, dwell;
    bool departed;
    uint32_t departure, last_aside, sampled, spent[4];
    uint8_t focus, follow, triangle;
    view_t second;
    bool right;
    uint8_t rises;
    mr_pose_t previous;
    bool active, paused, away, manual, stopped, pending_turn;
    uint32_t generation;
} speech_face_t;

enum { CONTACT, TRIANGLE, ASIDE, EMPHASIS };

// Soft time budgets, not a repeating choreography. Pauses and fresh input
// always win. Account for time actually spent, including truncated gestures.
static inline unsigned speech_focus(const speech_face_t *s, const view_history_t *views, uint32_t now)
{
    static const unsigned weight[] = {60, 15, 18, 7};
    int best = CONTACT, deficit = 0;
    uint32_t span = now - s->start;
    for (int i = 1; i <= EMPHASIS; ++i) {
        if (i == ASIDE && (now - s->last_aside < 3400 || !view_ready(views, now))) continue;
        int missing = (int)(span * weight[i] / 100) - (int)s->spent[i];
        if (missing > deficit) { best = i; deficit = missing; }
    }
    return best;
}

// One reaction per energy edge. Preserve cooldowns across adjacent streams.
static inline bool sound_reaction(speech_face_t *s, face_input_t *in,
                                  view_history_t *v, gaze_move_t *move)
{
    uint32_t now = in->now;
    if (s->pending_turn) {
        s->pending_turn = false;
        if (now - s->last_gesture > 150) return false;
        if (now - s->last_gesture < 60) {
            s->pending_turn = true;
            return true;
        }
    } else {
        if (!in->event || s->away || now - s->last_gesture < 1150) return false;
        v->roll = v->roll * 1664525u + 1013904223u;
        unsigned roll = (v->roll >> 8) % 100;
        if (in->event == SOUND_CLUSTER) {
            if (v->had_lift && now - v->last_lift < 3000) return false;
            v->last_lift = s->last_gesture = now;
            v->had_lift = true;
            s->rises = 0;
            in->cue = FACE_LIFT;
            return true;
        }
        if ((s->departed && now - s->departure < 3600) || !view_ready(v, now) || roll >= (in->event == SOUND_STRONG ? 50u : 30u))
            return false;
        bool combo = in->event == SOUND_STRONG && roll < 20 && in->blink_ready &&
                     (!v->had_combo || now - v->last_combo >= 7800);
        s->last_gesture = now;
        s->rises = 0;
        if (combo) {
            s->pending_turn = v->had_combo = true;
            v->last_combo = now;
            in->cue = FACE_COMBO;
            return true;
        }
        in->cue = FACE_FAST;
    }
    bool right = s->anchor <= 1050 || (s->anchor <= 1750 && v->last != VIEW_RIGHT + 1);
    int room = right ? 2100 - s->anchor : s->anchor - 700;
    int distance = room < 430 ? room : 430;
    v->previous = v->last;
    v->last = (right ? VIEW_RIGHT : VIEW_LEFT) + 1;
    v->started = s->last_aside = s->glance_at = now;
    v->cooldown = 5700;
    s->departed = true;
    s->departure = now;
    s->focus = ASIDE;
    s->away = true;
    s->second = VIEW_NONE;
    s->follow = 0;
    s->dwell = 960;
    *move = (gaze_move_t){s->anchor + (right ? distance : -distance), 1500, 150};
    return true;
}

static inline gaze_move_t speech_face_tick(speech_face_t *s, face_input_t *in,
        mr_pose_t pose, uint16_t anchor, bool manual, bool hold, view_history_t *views)
{
    const gaze_move_t none = {0};
    uint32_t now = in->now;
    bool sound = pose != MR_CLOSED;
    if (s->generation != in->generation) {
        s->generation = in->generation;
        s->pending_turn = false;
        s->rises = 0;
        s->previous = MR_CLOSED;
    }
    if (hold || !sound) s->pending_turn = false;
    bool first = !s->active || s->manual != manual || s->anchor != anchor;
    if (s->stopped || (first && !sound)) return none;
    if (first) {
        *s = (speech_face_t){.active = true, .manual = manual, .anchor = anchor,
            .generation = in->generation, .start = now, .last_voice = now, .last_gesture = now,
            .sampled = now, .last_aside = now, .right = anchor <= 1500};
    }
    s->spent[s->focus] += now - s->sampled;
    s->sampled = now;
    in->smile.phase = GAZE_SPEAK;
    in->smile.elapsed = now - s->start;
    if (pose == MR_OPEN && s->previous != MR_OPEN && s->rises < 255) ++s->rises;
    s->previous = pose;
    uint32_t quiet = now - s->last_voice;
    if (sound) s->last_voice = now;
    if (first || (sound && s->paused)) {
        bool resume = s->paused;
        s->paused = false;
        s->rises = 0;
        s->last_gesture = now;
        s->away = false;
        s->follow = 0;
        s->second = VIEW_NONE;
        s->focus = CONTACT;
        in->cue = resume ? FACE_RESUME : FACE_RETURN;
        return hold ? none : (gaze_move_t){anchor, 1500, 180};
    }
    if (!sound && !s->paused && quiet >= 150) {
        s->paused = true;
        s->rises = 0;
        in->cue = FACE_PAUSE;
        s->follow = 0;
        s->second = VIEW_NONE;
    }
    if (hold) return none;
    gaze_move_t reaction = {0};
    if (sound && !s->paused && sound_reaction(s, in, views, &reaction)) return reaction;
    if (s->away) {
        if (now - s->glance_at < s->dwell) return none;
        if (s->focus == ASIDE && s->second != VIEW_NONE && !s->paused) {
            view_t d = s->second;
            s->second = VIEW_NONE;
            s->glance_at = now;
            s->dwell = 960;
            views->previous = views->last;
            views->last = d + 1;
            in->cue = d == VIEW_SE || d == VIEW_SW ? FACE_SOFT : FACE_ASIDE;
            return view_target(anchor, d, false);
        }
        if (s->follow && !s->paused) {
            look_t point = (look_t)(s->follow - 1);
            s->follow = 0;
            s->glance_at = now;
            s->dwell = 880;
            if (point == LOOK_MOUTH) in->cue = FACE_DOWN;
            return gaze_landmark(anchor, point, s->right);
        }
        bool aside = s->focus == ASIDE;
        s->away = false;
        s->focus = CONTACT;
        s->last_gesture = now;
        if (aside) in->cue = FACE_RETURN;
        return (gaze_move_t){anchor, 1500, 190};
    }
    // Keep the interval across pauses even when resumption cuts a glance short.
    if (s->departed && now - s->departure < 3600) return none;
    if (s->paused) {
        // Avoid flicking down and back during short gaps between syllables.
        if (quiet >= 680 && quiet < 760 && now - s->last_gesture >= 1750) {
            s->departed = true;
            s->departure = now;
            s->focus = TRIANGLE;
            s->away = true;
            s->glance_at = now;
            s->dwell = 950;
            return gaze_landmark(anchor, LOOK_MOUTH, s->right);
        }
        return none;
    }
    if (pose != MR_OPEN || now - s->last_gesture < 1540) return none;
    unsigned focus = speech_focus(s, views, now);
    if (s->rises < (focus == ASIDE ? 1 : 3)) return none;
    if (!focus) return none;
    s->departed = true;
    s->departure = now;
    s->focus = focus;
    s->rises = 0;
    s->last_gesture = s->glance_at = now;
    s->away = true;
    s->right = !s->right;
    if (focus == ASIDE) {
        view_t d = view_begin(views, now, anchor, GAZE_SPEAK, 1990);
        if (d == VIEW_NONE) {
            s->away = false;
            s->focus = CONTACT;
            return none;
        }
        // One adjacent segment, never a sweep across the entire mechanism.
        s->second = VIEW_NONE;
        if (d == VIEW_NE || d == VIEW_NW)
            s->second = d == VIEW_NE ? VIEW_RIGHT : VIEW_LEFT;
        if (d == VIEW_LEFT || d == VIEW_RIGHT)
            s->second = d == VIEW_LEFT ? VIEW_SW : VIEW_SE;
        s->last_aside = now;
        s->dwell = s->second != VIEW_NONE ? 1030 : 1580;
        in->cue = d == VIEW_SW || d == VIEW_SE ? FACE_SOFT :
                  d == VIEW_UP ? FACE_LOOK_UP : d == VIEW_DOWN ? FACE_DOWN : FACE_ASIDE;
        return view_target(anchor, d, d == VIEW_UP);
    }
    in->cue = FACE_UP;
    if (focus == EMPHASIS) {
        s->dwell = 740;
        return gaze_landmark(anchor, LOOK_ACCENT, s->right);
    }
    s->dwell = 940;
    s->follow = 1 + ((s->triangle++ & 1) ? LOOK_MOUTH :
                    (s->right ? LOOK_LEFT : LOOK_RIGHT));
    return gaze_landmark(anchor, s->right ? LOOK_RIGHT : LOOK_LEFT, s->right);
}
