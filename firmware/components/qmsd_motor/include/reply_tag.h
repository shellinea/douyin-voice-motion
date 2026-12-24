#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

enum { TAG_RESET_MS = 180 };
typedef enum { TAG_BEFORE, TAG_WITH, TAG_AFTER } tag_time_t;
typedef struct {
    const char *name;
    uint8_t first, count;
    uint16_t hold_ms[3];
} tag_profile_t;

// Entries index reference_variants in reference_tracks.h.
static const tag_profile_t tag_profiles[] = {
    {"Happy", 0, 2, {1200,1800,2400}},
    {"Surprised", 2, 2, {1000,1500,2000}},
    {"Angry", 4, 2, {1150,1750,2400}},
    {"Aggrieved", 6, 1, {1250,1900,2600}},
    {"Sleepy", 7, 2, {1400,2100,2850}},
    {"Disdain", 9, 2, {1000,1550,2150}},
    {"Cute", 11, 3, {1100,1650,2250}},
    {"Quirky", 14, 2, {1000,1500,2050}},
    {"Confident", 16, 2, {1200,1800,2450}},
    {"GradualOpenEyes", 18, 1, {0}},
    {"Peek", 19, 2, {0}},
};

typedef struct {
    uint16_t duration, reset, speed, hold;
    uint8_t variant, strength;
    tag_time_t timing;
    uint32_t start;
    bool pending, playing, visible, drained;
} tag_plan_t;

static inline const char *standalone_tag_name(const char *name)
{
    if (name) for (unsigned i = 0; i < sizeof(tag_profiles)/sizeof(tag_profiles[0]); ++i)
        if (!strcasecmp(name, tag_profiles[i].name)) return tag_profiles[i].name;
    return NULL;
}

static inline uint32_t tag_duration_ms(tag_plan_t p)
{
    return p.duration;
}

static inline bool tag_visible(tag_plan_t p, uint32_t now)
{
    return p.visible && now-p.start < tag_duration_ms(p);
}

// 已开始的倾听眨眼必须完成。只暂停 2～5 号的表情计时，不阻塞音频和口型。
static inline tag_plan_t tag_visual_plan(tag_plan_t *p, bool blinking, uint32_t now)
{
    if (blinking && p->timing == TAG_WITH && tag_visible(*p, now)) {
        p->start = now;
        return (tag_plan_t){0};
    }
    return *p;
}

// Poll on the first payload without blocking UART, VAD or reset processing.
static inline bool tag_allow_audio(tag_plan_t *p, uint32_t now)
{
    if (!p->pending) return true;
    if (!p->visible && p->timing != TAG_AFTER) {
        p->start = now;
        p->visible = true;
    }
    if (p->timing == TAG_BEFORE && now-p->start < p->duration+p->reset) return false;
    p->pending = false;
    p->playing = true;
    if (p->timing == TAG_AFTER) p->start = now;
    return true;
}

static inline void tag_idle(tag_plan_t *p, uint32_t now)
{
    if (!p->playing || !p->drained) return;
    p->playing = false;
    // Natural audio completion must not truncate or restart a simultaneous pose.
    if (p->timing == TAG_WITH && tag_visible(*p, now)) return;
    p->visible = p->timing == TAG_AFTER;
    p->start = now;
}

tag_plan_t face_plan(const char *name, bool standalone);
void standalone_pose_set(tag_plan_t pose);
void reply_tag_arm(const char *name);
void reply_tag_cancel(void);
bool reply_tag_ready(void);
bool reply_tag_active(void);
void reply_tag_finish(void);
void reply_tag_idle(void);
