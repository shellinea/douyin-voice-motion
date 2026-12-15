#include "mouth_rhythm.h"
#include "mouth_rhythm_core.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

/* Initial estimates, not measured against D1306. Positive offset delays jaw
 * commands relative to PCM dispatch; calibrate against audio/video on board. */
#ifndef MOUTH_RHYTHM_OFFSET_US
#define MOUTH_RHYTHM_OFFSET_US 80000
#endif
#define MOUTH_REBASE_GAP_US  40000
#define MOUTH_STALL_CLOSE_US 120000

static portMUX_TYPE rhythm_lock = portMUX_INITIALIZER_UNLOCKED;
static mr_track_t track;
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
    feeding = false;
    gate = (mr_gate_t){0};
    origin_us = 0;
    sent_bytes = 0;
    portENTER_CRITICAL(&rhythm_lock);
    if (expire_us != 0 || track.open || track.count != 0) mr_track_cancel(&track);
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
    if (sent_bytes && enqueue_us > origin_us + media_time(sent_bytes) + MOUTH_REBASE_GAP_US) {
        mouth_rhythm_start();  /* An underrun-sized gap must not replay stale motion. */
    }
    if (!sent_bytes) origin_us = enqueue_us + MOUTH_RHYTHM_OFFSET_US;

    /* Only ServoCtrl edits the actuator. DSP is outside the critical section. */
    portENTER_CRITICAL(&rhythm_lock);
    expire_us = origin_us + media_time(sent_bytes + bytes) + MOUTH_STALL_CLOSE_US;
    portEXIT_CRITICAL(&rhythm_lock);

    for (size_t i = 0; i < bytes; ++i) {
        bool open;
        if (!mr_gate_push(&gate, pcm[i], &open)) continue;
        portENTER_CRITICAL(&rhythm_lock);
        bool ok = mr_track_push(&track, origin_us + media_time(sent_bytes + i + 1), open);
        portEXIT_CRITICAL(&rhythm_lock);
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
        portENTER_CRITICAL(&rhythm_lock);
        mr_track_push(&track, origin_us + media_time(sent_bytes), false);
        portEXIT_CRITICAL(&rhythm_lock);
    }
    feeding = false;
}

bool mouth_rhythm_target(int64_t now_us, uint32_t *revision, bool *open, bool *urgent)
{
    portENTER_CRITICAL(&rhythm_lock);
    if (expire_us && now_us >= expire_us) {
        if (track.open || track.count != 0) mr_track_cancel(&track);
        expire_us = 0;
    }
    mr_track_poll(&track, now_us);
    *revision = track.revision;
    *open = track.open;
    *urgent = track.urgent_close;
    portEXIT_CRITICAL(&rhythm_lock);
    return *revision != 0;
}
