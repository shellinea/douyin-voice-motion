#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

enum { DOA_MOVE_MS = 180, DOA_HOLD_MS = 2000 };
typedef enum { EYE_EXPLICIT = 0, EYE_AMBIENT, EYE_DOA, EYE_GAZE, CORNER_AMBIENT, CORNER_SMILE, BROW_AMBIENT, BROW_FACE, REPLY_TAG, JAW_RETURN, BROW_LISTEN } eye_origin_t;

// Legacy one-byte frames and the D1306 2.0.2 little-endian int report.
static inline int doa_decode(const uint8_t *p, size_t n)
{
    if (!p || (n != 1 && n != 4) || p[0] > 180) return -1;
    if (n == 4 && (p[1] || p[2] || p[3])) return -1;
    return p[0];
}

// Horizontal axis only. Zero is not a valid pulse.
static inline uint16_t doa_pulse_us(int degrees)
{
    if (degrees < 0 || degrees > 180) return 0;
    if (degrees <= 45) return 2100;
    if (degrees < 90) return 1800;
    if (degrees <= 105) return 1500;
    if (degrees <= 135) return 1050;
    return 700;
}

// One bounded reservation per VAD. Never aim using the preceding utterance.
// Wake-up may also report an angle without a preceding VAD.
// Only reserve the motors for 900 ms. D1306 acquisition and computation
// each have a separate 1 s timeout, so a valid report can arrive later.
enum { DOA_WAIT_MS = 900, DOA_REPORT_MS = 2000, DOA_CENTER_GRACE_MS = 35 };
typedef struct {
    uint32_t start, received, turn, round;
    int angle;
    bool awaiting, pending, moving;
} doa_gate_t;

static inline void doa_begin(doa_gate_t *g, uint32_t now)
{
    ++g->round;
    g->pending = false;
    g->awaiting = true;
    g->start = now;
}

static inline void doa_report(doa_gate_t *g, int angle, uint32_t now)
{
    if (!doa_pulse_us(angle)) return;
    g->pending = true;
    g->angle = angle;
    g->received = now;
}

// A centre report received in time may still be waiting for correction.
static inline bool doa_fresh_vad(const doa_gate_t *g, uint32_t now)
{
    return g->awaiting && (now - g->start < DOA_REPORT_MS ||
        (g->pending && g->received - g->start < DOA_REPORT_MS &&
         now - g->received < DOA_CENTER_GRACE_MS + 30));
}

static inline bool doa_waiting(const doa_gate_t *g, uint32_t now)
{
    return (g->awaiting && now - g->start < DOA_WAIT_MS) ||
           (g->pending && now - g->received < DOA_WAIT_MS) ||
           (g->moving && now - g->turn < DOA_MOVE_MS);
}

static inline int doa_poll(doa_gate_t *g, uint32_t now, bool blocked)
{
    if (now - g->turn >= DOA_MOVE_MS) g->moving = false;
    if (blocked || !doa_fresh_vad(g, now)) g->awaiting = false;
    if (blocked || now - g->received >= DOA_WAIT_MS) g->pending = false;
    if (!g->pending) return -1;
    // Wake-up sometimes reports centre just before the measured side angle.
    if (doa_pulse_us(g->angle) == 1500 && now - g->received < DOA_CENTER_GRACE_MS)
        return -1;
    g->pending = g->awaiting = false;
    g->moving = true;
    g->turn = now;
    return g->angle;
}

void doa_vad_start(void);
void doa_report_angle(int angle, bool playing);
bool doa_defer_expression(void);

// All eye control and reset requests share the hold. STOP bypasses this gate.
static inline bool doa_blocks(uint8_t servo_num, eye_origin_t horizontal,
                              bool started, uint32_t now, uint32_t start, uint32_t duration)
{
    return (servo_num == 3 || servo_num == 4) && horizontal == EYE_DOA &&
           (!started || (uint32_t)(now - start) < duration);
}
