#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Zero means no fresh decision, not another expression. */
typedef enum { LN_NONE=0, LN_NORMAL=1, LN_HIGH=2, LN_PAUSE=4 } listen_kind_t;
typedef struct {
    listen_kind_t kind;
    uint16_t pulse, out, hold, back;
    uint8_t blinks, open_hold;
} listen_move_t;
void listen_vad(bool active);
uint32_t listen_session(void);
bool listen_active(void);
void listen_feed(uint32_t session, const uint8_t *pcm, size_t bytes);
/* ServoCtrl only: take the most recent decision at an action boundary. */
listen_move_t listen_take(bool completed_hold, uint32_t random_bits);
