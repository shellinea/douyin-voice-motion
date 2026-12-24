#include "face_motion.h"
#include "speech_face.h"
#include "sync_types.inc"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef enum { MOTOR_STATE_IDLE, MOTOR_STATE_PLAYER_ING, MOTOR_STATE_SILENT_ING,
               MOTOR_STATE_EXPRESSION, MOTOR_STATE_TURN_ON, MOTOR_STATE_TURN_OFF } MotorState;
static Servo_status_t servo_status[5];
static gaze_t gaze;
static doa_gate_t focus;
static speech_face_t speech;
static uint32_t tick;
static MotorState qmsd_motor_get_state(void) { return MOTOR_STATE_PLAYER_ING; }
#define qmsd_motor_action_protected() false
#define qmsd_motor_get_lock_status() false
#define portENTER_CRITICAL(m)
#define portEXIT_CRITICAL(m)
#define focus_ms() tick
#define ESP_LOGI(...)
#define ESP_LOGW(...)
#include "sync_jaw.inc"

static bool poll(tag_plan_t *p, uint32_t now)
{
    face_input_t frame={0};
    bool show=false;
    tick=now;
    tag_plan_t plan=tag_visual_plan(p,servo_status[4].sequence.listen_blink,now);
    focus_poll(&frame,&speech,MR_OPEN,&plan,false,&show);
    apply_tag_channels(&plan,show,now);
    return show;
}

static void reset(void)
{
    memset(servo_status,0,sizeof servo_status);
    gaze=(gaze_t){.phase=GAZE_SPEAK};
    speech=(speech_face_t){0};
    focus=(doa_gate_t){0};
}

static void check_variant(unsigned variant, unsigned strength, uint32_t start)
{
    reset();
    tag_plan_t p={.variant=variant,.strength=strength,.speed=400,.timing=TAG_WITH,
        .duration=variant>=18 ? 5500 : tag_entry_ms(variant,400)+1200,.reset=400,.pending=true};
    assert(tag_allow_audio(&p,start));
    gaze_located(&gaze,30,start-50);
    servo_status[0].sequence=(ServoSequence_t){.eye_origin=REPLY_TAG,.step_count=1};
    for(unsigned age=0;age<p.duration;age+=10) {
        uint32_t now=start+age;
        if(age==100 || age==500) {
            doa_begin(&focus,now);
            doa_report(&focus,age==100 ? 120 : 160,now);
        }
        assert(poll(&p,now));
        assert(!servo_status[0].sequence.step_count && !tag_sample(&p,0,now).pulse);
        for(unsigned i=1;i<=4;i++) {
            ServoSequence_t *s=&servo_status[i].sequence;
            assert(s->eye_origin==((i==2 || i==3) ? EYE_GAZE : REPLY_TAG));
            assert(s->steps[0].target_pulse==tag_sample(&p,i,now).pulse);
        }
    }
    assert(!poll(&p,start+p.duration));
    assert(!servo_status[0].sequence.step_count);
    assert(servo_status[1].sequence.eye_origin==CORNER_SMILE);
    assert(servo_status[4].sequence.eye_origin==BROW_FACE);
    assert(servo_status[2].sequence.steps[0].target_pulse==700);
    assert(servo_status[3].sequence.steps[0].target_pulse==1500);
    assert(!poll(&p,start+p.duration+10) && speech.active && speech.anchor==700);
}

int main(void)
{
    for(unsigned v=0;v<21;v++) for(unsigned a=0;a<3;a++)
        check_variant(v,a,UINT32_MAX-300);
    reset();
    tag_plan_t p=motion_pick("Angry",false,TAG_WITH+3);
    assert(tag_allow_audio(&p,1000));
    servo_status[4].sequence.listen_blink=true;
    for(unsigned t=1000;t<4000;t+=10) assert(!poll(&p,t));
    servo_status[4].sequence.listen_blink=false;
    assert(poll(&p,4000));
    assert(servo_status[2].sequence.steps[0].target_pulse==2100);
    assert(!servo_status[0].sequence.step_count);
    // VAD cancels the expression and a new angle must take over immediately.
    p=(tag_plan_t){0};
    gaze.phase=GAZE_LISTEN;
    doa_begin(&focus,4020);
    doa_report(&focus,120,4020);
    assert(!poll(&p,4020));
    assert(servo_status[2].sequence.eye_origin==EYE_DOA);
    assert(servo_status[2].sequence.steps[0].target_pulse==1050);
    reset();
    p=motion_pick("Happy",false,TAG_WITH);
    assert(tag_allow_audio(&p,100));
    assert(poll(&p,100));
    assert(!poll(&p,100+p.duration));
    assert(servo_status[2].sequence.steps[0].target_pulse==1500);
    puts("Sync 21 x 3: jaw free, four tracks, held and updated DOA, return, wrap, blink and barge-in PASS");
}
