#include "mouth_rhythm.h"
#include "mouth_rhythm_core.h"
#include "brow_rhythm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#include "esp_timer.h"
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

/* Same presentation clock, independent queue. Dropping a cosmetic event
 * must never stall audio or invalidate mouth targets. */
static brow_gate_t brow;
typedef struct { int64_t due_us; brow_kind_t kind; } brow_event_t;
static brow_event_t brow_queue[BR_QUEUE_SIZE];
static uint8_t brow_head, brow_count;
static int64_t brow_tail_us;

static void brow_enqueue(brow_kind_t kind, int64_t due_us)
{
    if (!kind) return;
    portENTER_CRITICAL(&rhythm_lock);
    if (brow_count < BR_QUEUE_SIZE) {
        brow_queue[(brow_head + brow_count) % BR_QUEUE_SIZE] = (brow_event_t){due_us, kind};
        ++brow_count;
    }
    portEXIT_CRITICAL(&rhythm_lock);
}

static void brow_feed_window(uint64_t energy, int64_t due_us)
{
    brow_enqueue(brow_window(&brow, (uint32_t)(energy / MR_WINDOW_SAMPLES), due_us), due_us);
}

bool brow_owns_tail(int64_t now_us)
{
    portENTER_CRITICAL(&rhythm_lock);
    bool active = now_us < brow_tail_us;
    portEXIT_CRITICAL(&rhythm_lock);
    return active;
}

brow_kind_t brow_take(int64_t now_us)
{
    brow_kind_t kind = BR_NONE;
    portENTER_CRITICAL(&rhythm_lock);
    while (brow_count && brow_queue[brow_head].due_us <= now_us) {
        brow_event_t ev = brow_queue[brow_head];
        brow_head = (brow_head + 1) % BR_QUEUE_SIZE;
        --brow_count;
        if (now_us - ev.due_us <= BR_LATE_US && !brow_is_blink(kind)) kind = ev.kind;
    }
    portEXIT_CRITICAL(&rhythm_lock);
    return kind;
}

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
    brow = (brow_gate_t){0};
    origin_us = 0;
    sent_bytes = 0;
    portENTER_CRITICAL(&rhythm_lock);
    brow_head = brow_count = 0;
    brow_tail_us = 0;
    if (expire_us != 0 || track.pose || track.count != 0) mr_track_cancel(&track);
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
        LAB_LOG("rebase bytes=%llu", (unsigned long long)sent_bytes);
        mouth_rhythm_start();  /* An underrun-sized gap must not replay stale motion. */
    }
    if (!sent_bytes) {
        origin_us = enqueue_us + MOUTH_RHYTHM_OFFSET_US;
        LAB_LOG("pcm_start_us=%lld origin_us=%lld", (long long)enqueue_us, (long long)origin_us);
    }

    /* Only ServoCtrl edits the actuator. DSP is outside the critical section. */
    portENTER_CRITICAL(&rhythm_lock);
    expire_us = origin_us + media_time(sent_bytes + bytes) + MOUTH_STALL_CLOSE_US;
    /* RUNNING can clear before the delayed output-mute marker arrives. */
    brow_tail_us = origin_us + media_time(sent_bytes + bytes) + 800000;
    portEXIT_CRITICAL(&rhythm_lock);

    for (size_t i = 0; i < bytes; ++i) {
        mr_pose_t pose;
        bool changed = mr_gate_push(&gate, pcm[i], &pose);
        if (!gate.half_sample && gate.samples == 0)
            brow_feed_window(gate.window_energy, origin_us + media_time(sent_bytes + i + 1));
        if (!changed) continue;
        portENTER_CRITICAL(&rhythm_lock);
        bool ok = mr_track_push(&track, origin_us + media_time(sent_bytes + i + 1), pose);
        portEXIT_CRITICAL(&rhythm_lock);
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
        /* Hardware output FINISH, not a cloud packet. Cancel, rebase and
         * force-stop never come through here with a live stream. */
        if (brow.voiced >= BR_WARMUP) {
            int64_t due = origin_us + media_time(sent_bytes);
#ifdef ESP_PLATFORM
            int64_t now = esp_timer_get_time();
            if (now > due) due = now;
#endif
            if (due <= origin_us + media_time(sent_bytes) + 350000)
                brow_enqueue(BR_END_BLINK, due);
        }
        portENTER_CRITICAL(&rhythm_lock);
        mr_track_push(&track, origin_us + media_time(sent_bytes), MR_CLOSED);
        portEXIT_CRITICAL(&rhythm_lock);
    }
    feeding = false;
}

bool mouth_rhythm_target(int64_t now_us, uint32_t *revision, mr_pose_t *pose, bool *urgent)
{
    portENTER_CRITICAL(&rhythm_lock);
    if (expire_us && now_us >= expire_us) {
        if (track.pose || track.count != 0) mr_track_cancel(&track);
        expire_us = 0;
        /* Brow cues expire by their own timestamps, including late FINISH. */
    }
    mr_track_poll(&track, now_us);
    *revision = track.revision;
    *pose = track.pose;
    *urgent = track.urgent_close;
    portEXIT_CRITICAL(&rhythm_lock);
    return *revision != 0;
}
