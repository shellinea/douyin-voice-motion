// Motor-task queue and reset paths with deterministic FreeRTOS substitutes.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "reply_tag.h"

enum { CMD_SET_STATE, CMD_SET_EXPRESSION, CMD_RESET_ALL };
enum { MOTOR_STATE_IDLE, MOTOR_STATE_EXPRESSION, MOTOR_STATE_TURN_ON,
       MOTOR_STATE_TURN_OFF, MOTOR_STATE_RESET_ALL_MOTOR, MOTOR_STATE_SILENT_ING };
typedef struct {
    int type;
    union { int state; struct {char expr_name[32]; unsigned duration_ms;}; } data;
} MotorCommand;
typedef struct { MotorCommand items[4]; unsigned count; } Queue;
typedef Queue *QueueHandle_t;
static Queue normal, actions;
static QueueHandle_t motor_queue=&normal;
static struct {
    bool lock_status, state_changed, state_finished;
    int previous_state, current_state;
    unsigned state_entry_tick;
    struct { unsigned duration; bool is_start; } expression;
} motor_ctrl;
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
#define UPDATE_INTERVAL_MS 30
#define portTICK_PERIOD_MS 1
#define xTaskGetTickCount() now
#define ESP_LOGI(...)
#define uxQueueMessagesWaiting(q) ((q)->count)
#define xQueueReset(q) ((q)->count=0)
#define strlcpy(dst,src,n) snprintf(dst,n,"%s",src)
static int xQueueSend(Queue *q,MotorCommand *msg,int wait){
    if(q->count==4) return 0;
    q->items[q->count++]=*msg; return 1;
}
static int xQueueReceive(Queue *q,MotorCommand *msg,int wait){
    if(!q->count) return 0;
    *msg=q->items[0]; --q->count;
    memmove(q->items,q->items+1,q->count*sizeof(*msg)); return 1;
}
#include "action_flags.inc"
#include "action_submit.inc"
static MotorCommand cmd;
static bool resetting;
static unsigned reset_ms=180, resets;
#define standalone_pose_set(x) (++resets)
#define reset_All_sequence_for_transition_time(x) (++resets)
#include "action_select.inc"
static void advance(unsigned now){
    switch (motor_ctrl.current_state) {
        case MOTOR_STATE_EXPRESSION:
#include "action_end.inc"
        default: break;
    }
}
int main(void){
    action_queue=&actions;
    MotorCommand state={.type=CMD_SET_STATE,.data.state=MOTOR_STATE_SILENT_ING};
    assert(qmsd_motor_queue_action("mouth",5000));
    assert(qmsd_motor_action_protected());
    assert(xQueueSend(&normal,&state,0));
    assert(motor_next_command(&cmd,false));
    assert(!strcmp(cmd.data.expr_name,"mouth"));
    motor_ctrl.current_state=MOTOR_STATE_EXPRESSION;
    motor_ctrl.expression.duration=5000;
    assert(qmsd_motor_queue_action("blink",5000));
    for(unsigned t=0;t<5240;t+=10){
        if(t==3110 || t==4430 || t==5100) assert(xQueueSend(&normal,&state,0));
        if(t==1000) {
            MotorCommand ordinary={.type=CMD_SET_EXPRESSION};
            queued_expressions++;
            assert(xQueueSend(&normal,&ordinary,0));
        }
        assert(!motor_next_command(&cmd,true));
        assert(!strcmp(cmd.data.expr_name,"mouth"));
        advance(t);
        assert(resets==(t>=5000) && action_active);
    }
    advance(5240);
    assert(!action_active && !queued_expressions && qmsd_motor_action_protected());
    assert(motor_next_command(&cmd,false) && !strcmp(cmd.data.expr_name,"blink"));
    assert(qmsd_motor_queue_action("Happy",0));
    state.data.state=MOTOR_STATE_TURN_OFF;
    assert(xQueueSend(&normal,&state,0));
    assert(motor_next_command(&cmd,true) && cmd.data.state==MOTOR_STATE_TURN_OFF);
    assert(!qmsd_motor_action_protected());
    assert(qmsd_motor_queue_action("blink",5000));
    state.type=CMD_RESET_ALL; assert(xQueueSend(&normal,&state,0));
    assert(motor_next_command(&cmd,false) && cmd.type==CMD_RESET_ALL);
    assert(!qmsd_motor_action_protected());
    // VAD before pickup must flush all old commands.
    assert(qmsd_motor_queue_action("mouth",5000));
    assert(qmsd_motor_queue_action("blink",5000));
    qmsd_motor_interrupt_action();
    assert(!qmsd_motor_action_protected() && !motor_next_command(&cmd,false));
    // VAD during a direct servo action, then a new command in the next round.
    assert(qmsd_motor_queue_action("mouth",5000) && motor_next_command(&cmd,false));
    assert(qmsd_motor_queue_action("blink",5000));
    unsigned before=resets;
    qmsd_motor_interrupt_action();
    qmsd_motor_interrupt_action();
    assert(!qmsd_motor_action_protected());
    assert(qmsd_motor_queue_action("Happy",0));
    assert(motor_next_command(&cmd,true) && cmd.type==CMD_SET_STATE);
    assert(cmd.data.state==MOTOR_STATE_SILENT_ING && resets==before+1);
    assert(motor_next_command(&cmd,false) && !strcmp(cmd.data.expr_name,"Happy"));
    qmsd_motor_interrupt_action();
    assert(motor_next_command(&cmd,true) && !qmsd_motor_action_protected());
    assert(resets==before+1);
    // Power lock wins even if VAD coincides with shutdown.
    assert(qmsd_motor_queue_action("mouth",5000) && motor_next_command(&cmd,false));
    motor_ctrl.lock_status=true;
    state.type=CMD_SET_STATE; state.data.state=MOTOR_STATE_TURN_OFF;
    assert(xQueueSend(&normal,&state,0));
    qmsd_motor_interrupt_action();
    assert(motor_next_command(&cmd,true) && cmd.data.state==MOTOR_STATE_TURN_OFF);
    assert(resets==before+1);
    puts("Action FIFO, barge-in, stale queue, reset window and power override PASS");
}
