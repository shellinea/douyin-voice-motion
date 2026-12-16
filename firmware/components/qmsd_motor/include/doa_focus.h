#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

enum { DOA_MOVE_MS = 180, DOA_HOLD_MS = 2000 };
typedef enum { EYE_EXPLICIT = 0, EYE_AMBIENT, EYE_DOA } eye_origin_t;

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

// The ServoCtrl task owns the timer. Repeated reports never extend the hold.
static inline bool doa_blocks(eye_origin_t incoming, eye_origin_t horizontal,
                              bool started, uint32_t now, uint32_t start, uint32_t duration)
{
    return incoming != EYE_EXPLICIT && horizontal == EYE_DOA &&
           (!started || (uint32_t)(now - start) < duration);
}
