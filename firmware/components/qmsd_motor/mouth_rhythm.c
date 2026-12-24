#include "mouth_rhythm.h"
#include "mouth_rhythm_core.h"
#include "sound_events.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#ifdef CONFIG_MOUTH_LAB
#include "esp_log.h"
#define LAB_LOG(...) ESP_LOGI("jaw_lab", __VA_ARGS__)
#else
#define LAB_LOG(...) ((void)0)
#endif

/* Initial estimates, not measured against D1306. Positive offset delays jaw
 * commands relative to PCM dispatch; calibrate against audio/video on board. */
#ifndef MOUTH_RHYTHM_OFFSET_US
#define MOUTH_RHYTHM_OFFSET_US (-50000)
#endif
#define FACE_OFFSET_US 80000
#define MOUTH_REBASE_GAP_US  40000
#define MOUTH_STALL_CLOSE_US 120000

static portMUX_TYPE rhythm_lock = portMUX_INITIALIZER_UNLOCKED;
static mr_track_t track, face_track;
static sound_detector_t detector;
enum { SOUND_QUEUE = 16 };
static struct { int64_t due; sound_event_t kind; } accents[SOUND_QUEUE];
static unsigned accent_head, accent_count;
static uint32_t generation;
static mr_gate_t gate;
static bool feeding;
static int64_t origin_us;
static uint64_t sent_bytes;
static int64_t expire_us;

/* 16000 Hz, one signed 16-bit sample: 32 bytes/ms. */
static int64_t media_time(uint64_t bytes)
{
    return (int64_t)(bytes * 125 / 4);
}

void mouth_rhythm_cancel(void)
{
    if (feeding) LAB_LOG("cancel bytes=%llu", (unsigned long long)sent_bytes);
    feeding = false;
    gate = (mr_gate_t){0};
    detector = (sound_detector_t){0};
    origin_us = 0;
    sent_bytes = 0;
    portENTER_CRITICAL(&rhythm_lock);
    if (expire_us != 0 || track.pose || track.count != 0) mr_track_cancel(&track);
    mr_track_cancel(&face_track);
    accent_head = accent_count = 0;
    ++generation;
    expire_us = 0;
    portEXIT_CRITICAL(&rhythm_lock);
}

void mouth_rhythm_start(void)
{
    mouth_rhythm_cancel();
    feeding = true;
}

void mouth_rhythm_feed(const uint8_t *pcm, size_t bytes, int64_t enqueue_us)
{
    if (!feeding || !bytes) return;
    if (sent_bytes && enqueue_us > origin_us + FACE_OFFSET_US + media_time(sent_bytes) + MOUTH_REBASE_GAP_US) {
        LAB_LOG("rebase bytes=%llu", (unsigned long long)sent_bytes);
        mouth_rhythm_start();  /* An underrun-sized gap must not replay stale motion. */
    }
    if (!sent_bytes) {
        origin_us = enqueue_us;
        LAB_LOG("pcm_start_us=%lld origin_us=%lld", (long long)enqueue_us, (long long)origin_us);
    }

    /* Only ServoCtrl edits the actuator. DSP is outside the critical section. */
    portENTER_CRITICAL(&rhythm_lock);
    expire_us = origin_us + media_time(sent_bytes + bytes) + MOUTH_STALL_CLOSE_US;
    portEXIT_CRITICAL(&rhythm_lock);

    for (size_t i = 0; i < bytes; ++i) {
        mr_pose_t pose = gate.pose;
        bool changed = mr_gate_push(&gate, pcm[i], &pose);
        if (gate.half_sample || gate.samples) continue;
        sound_event_t event = sound_window(&detector, gate.window_power);
        if (!changed && !event) continue;
        int64_t due = origin_us + media_time(sent_bytes + i + 1);
        // Use available lookahead only. Keep EOF, face and watchdog on PCM time.
        int64_t jaw_due = due + MOUTH_RHYTHM_OFFSET_US;
        if (jaw_due < enqueue_us) jaw_due = enqueue_us;
        portENTER_CRITICAL(&rhythm_lock);
        bool ok = !changed || mr_track_push(&track, jaw_due, pose);
        // A backed-up expression queue must never cancel the jaw.
        if (changed && !mr_track_push(&face_track, due + FACE_OFFSET_US, pose)) {
            accent_count = 0;
            ++generation;
            mr_track_push(&face_track, due + FACE_OFFSET_US, pose);
        }
        if (event && accent_count < SOUND_QUEUE) {
            unsigned slot = (accent_head + accent_count++) % SOUND_QUEUE;
            accents[slot].due = due + FACE_OFFSET_US;
            accents[slot].kind = event;
        }
        portEXIT_CRITICAL(&rhythm_lock);
        if (!changed) continue;
        LAB_LOG("target_ms=%lld pose=%d queued=%d",
                (long long)(media_time(sent_bytes + i + 1) / 1000), (int)pose, (int)ok);
        if (!ok) {
            /* Overflow already invalidated the old targets; wait for another stream. */
            mouth_rhythm_cancel();
            return;
        }
    }
    sent_bytes += bytes;
}

void mouth_rhythm_finish(void)
{
    if (feeding && sent_bytes) {
        LAB_LOG("pcm_end bytes=%llu", (unsigned long long)sent_bytes);
        portENTER_CRITICAL(&rhythm_lock);
        int64_t end = origin_us + media_time(sent_bytes);
        mr_track_push(&track, end, MR_CLOSED);
        mr_track_push(&face_track, end + FACE_OFFSET_US, MR_CLOSED);
        portEXIT_CRITICAL(&rhythm_lock);
    }
    feeding = false;
}

bool mouth_rhythm_poll(int64_t now_us, uint32_t *revision, mr_pose_t *pose, bool *urgent, face_audio_t *face)
{
    portENTER_CRITICAL(&rhythm_lock);
    if (expire_us && now_us >= expire_us) {
        if (track.pose || track.count != 0) mr_track_cancel(&track);
        if (now_us >= expire_us + FACE_OFFSET_US) {
            mr_track_cancel(&face_track);
            accent_count = 0;
            ++generation;
            expire_us = 0;
        }
    }
    mr_track_poll(&face_track, now_us);
    *face = (face_audio_t){.pose = face_track.pose, .generation = generation};
    while (accent_count && accents[accent_head].due <= now_us) {
        if (now_us - accents[accent_head].due <= 80000)
            face->event = accents[accent_head].kind;
        accent_head = (accent_head + 1) % SOUND_QUEUE;
        --accent_count;
    }
    mr_track_poll(&track, now_us);
    *revision = track.revision;
    *pose = track.pose;
    *urgent = track.urgent_close;
    portEXIT_CRITICAL(&rhythm_lock);
    return *revision != 0;
}

bool mouth_rhythm_target(int64_t now_us, uint32_t *revision, mr_pose_t *pose, bool *urgent)
{
    face_audio_t unused;
    return mouth_rhythm_poll(now_us, revision, pose, urgent, &unused);
}
