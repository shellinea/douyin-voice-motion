#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "dialogue_face.h"
#include "face_motion.h"
#include "listen_rhythm.h"
#include "servo_types.inc"

static Servo_status_t servo_status[5];
typedef enum { IDLE, MOTOR_STATE_PLAYER_ING, MOTOR_STATE_TURN_ON, MOTOR_STATE_TURN_OFF,
               MOTOR_STATE_RESET_ALL_MOTOR, MOTOR_STATE_SLEEP_ING } MotorState;
static MotorState player;
static MotorState qmsd_motor_get_state(void) { return player; }
static unsigned draw;
#define listen_take(held, ignored) listen_take(held, draw)
#include "listen_brow.inc"
#undef listen_take

/* Run the real sequence timer at 10 ms intervals, replacing only the driver and RTOS. */
#define ESP_LOGI(...)
#define ESP_LOGW(...)
#define ESP_LOGE(...)
#define pdMS_TO_TICKS(ms) (ms)
#define xTaskGetTickCount() tick
#define ESP_OK 0
static unsigned fades, pulses[4], times[4];
static int fade(unsigned pulse, unsigned ms)
{
    assert(fades < 4);
    pulses[fades]=pulse;
    times[fades++]=ms;
    return ESP_OK;
}
#define user_set_fade_with_time(mode,ch,pulse,ms,wait) fade(pulse,ms)
static void run_step(unsigned tick)
{
    Servo_status_t *status=&servo_status[4];
    ServoSequence_t *seq=&status->sequence;
    do {
#include "listen_step.inc"
    } while (0);
}

static void feed(int16_t volume, unsigned frames)
{
    int16_t pcm[320];
    for (int i=0; i<320; ++i) pcm[i]=volume;
    while (frames--) listen_feed(listen_session(), (uint8_t *)pcm, sizeof pcm);
}

static void check_group(unsigned bits)
{
    draw=bits;
    fades=0;
    player=IDLE;
    ServoSequence_t *s=&servo_status[4].sequence;
    *s=(ServoSequence_t){0};
    face_input_t f={.smile={.allowed=true,.phase=GAZE_LISTEN}};
    listen_vad(true);
    feed(2200,20);
    feed(0,8);
    apply_listen_brow(s,f,false);
    unsigned count=1+(bits&1), slow=bits/6, duration=count*(slow ? 1500 : 440);
    assert(s->listen_blink && s->step_count==count*2);
    player=MOTOR_STATE_TURN_OFF;
    assert(!blink_blocks_control(s));
    player=IDLE;
    feed(8500,20);
    for (unsigned t=0; t<duration; t+=10) {
        apply_listen_brow(s,f,false);
        player=MOTOR_STATE_PLAYER_ING;
        assert(blink_blocks_control(s));
        apply_listen_brow(s,f,false);
        tag_channel(5,2000,180);
        player=IDLE;
        assert(s->listen_blink && s->eye_origin==BROW_LISTEN && s->step_count==2*count);
        run_step(t);
        assert(s->listen_blink==(t+10<duration));
    }
    assert(!s->step_count && !blink_blocks_control(s) && fades==2*count);
    for (unsigned i=0;i<fades;i++) {
        assert(pulses[i]==(i%2 ? 1500 : 600+25*(bits/2%3)));
        assert(times[i]==(i%2 ? (slow ? 600 : 140) : (slow ? 500 : 120)));
    }
    feed(2200,30);
    apply_listen_brow(s,f,false);
    assert(!s->listen_blink && s->steps[0].target_pulse==900+50*(bits/2%3));
}

int main(void)
{
    ServoSequence_t *s = &servo_status[4].sequence;
    face_input_t f = {.smile={.allowed=true,.phase=GAZE_LISTEN}};
    listen_vad(true);
    feed(2200, 20);
    s->step_count = 1;
    s->eye_origin = EYE_EXPLICIT;
    apply_listen_brow(s,f,false);
    assert(s->eye_origin == EYE_EXPLICIT);
    s->eye_origin = REPLY_TAG;
    apply_listen_brow(s,f,false);
    assert(s->eye_origin == REPLY_TAG);
    s->eye_origin = BROW_FACE;
    apply_listen_brow(s,f,true);
    assert(s->eye_origin == BROW_FACE);
    apply_listen_brow(s,f,false);
    assert(s->eye_origin == BROW_LISTEN && s->step_count == 2);
    assert(s->steps[0].target_pulse == 900 && s->steps[1].target_pulse == 1500);
    assert(s->steps[0].transition_time == 100 && s->steps[0].hold_time == 500);
    assert(s->steps[1].transition_time == 180 && s->steps[1].hold_time == 0);
    feed(8500,20);
    apply_listen_brow(s,f,false);
    assert(s->steps[0].target_pulse == 900);
    s->current_step = 1;
    apply_listen_brow(s,f,false);
    assert(s->steps[0].target_pulse == 1900);
    feed(0,8);
    listen_vad(false);
    f.smile.phase = GAZE_WAIT;
    s->current_step = 1;
    apply_listen_brow(s,f,false);
    assert(s->listen_blink && s->step_count == 2 && s->steps[1].target_pulse == 1500);
    listen_vad(true);
    f.smile.phase = GAZE_LISTEN;
    feed(2300,20);
    s->current_step = 1;
    apply_listen_brow(s,f,false);
    assert(s->listen_blink && s->steps[0].target_pulse == 600);
    *s = (ServoSequence_t){0};
    apply_listen_brow(s,f,false);
    assert(!s->listen_blink && s->steps[0].target_pulse == 900);
    player = MOTOR_STATE_PLAYER_ING;
    apply_listen_brow(s,f,false);
    assert(s->step_count == 1 && s->steps[0].target_pulse == 1500);
    player = 0;
    f.smile.phase = GAZE_SPEAK;
    apply_listen_brow(s,f,false);
    assert(s->eye_origin != BROW_LISTEN);
    for (unsigned bits=0;bits<12;bits++) check_group(bits);
    puts("Listening brow: 12 complete groups, timing, playback, tag, power and latest pose PASS");
}
