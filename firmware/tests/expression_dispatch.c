#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include "reply_tag.h"
#include "capture.inc"
typedef enum { MOTOR_STATE_IDLE, MOTOR_STATE_EXPRESSION, MOTOR_STATE_SILENT_ING,
    MOTOR_STATE_SLEEP_ING, MOTOR_STATE_PLAYER_ING } MotorState;
static MotorState actual;
static int pending, locked, sent, action, poses, now;
static char last[64];
static bool protected_action;
#define qmsd_motor_action_protected() protected_action
#define ESP_LOGI(...)
#define ESP_LOGW(...)
#define ESP_LOGE(...)
#define pdMS_TO_TICKS(x) (x)
#define xTaskGetTickCount() now
#define vTaskDelay(x) ((void)0)
#define audio_hardware_lock_player() (++locked)
#define audio_hardware_unlock_player() (--locked)
#define audio_hardware_in_chat() 1
#define audio_hardware_get_player_ignore() 0
#define audio_hardware_ignore_player()
#define audio_hardware_unignore_player()
#define audio_player_in_running() 0
#define audio_player_play_url(...)
#define audio_player_stop_and_wait()
#define aiha_allinone_req_stop_all_async()
#define aiha_allinone_req_get_set_silent_mode(...) 0
#define reply_tag_active() 0
#define reply_tag_cancel()
#define qmsd_motor_expression_pending() pending
#define qmsd_motor_get_state() actual
static void qmsd_motor_set_state(MotorState m){ ++sent; actual=m; }
static void qmsd_motor_set_expression(const char *name, uint32_t ms){
    ++poses; pending=1; strcpy(last,name);
}
static bool qmsd_motor_queue_action(const char *name,uint32_t ms){
    qmsd_motor_set_expression(name,ms);
    return protected_action=true;
}
static bool aiha_allinone_req_get_xq_action(char *buf,uint8_t *id){
    *id=action; action=0; return *id!=0;
}
#define standalone_pose_set(x) ((void)0)
static void qmsd_motor_interrupt_action(void) {
    if(protected_action) pending=0;
    protected_action=false;
}
#include "motor_dispatch.inc"
static uint32_t expression_start_time;
static void tick(void){
    char set_silent_mode[256];
    uint8_t set_silent_mode_index;
    const uint32_t wait_expression_time=6000;
    now+=10;
#include "motor_poll.inc"
}
static void vad(void){
    enum { CHAT_EVENT_SINGLE_CHAT_START=1, CHAT_EVENT_CONTINUOUS_CHAT_START=2,
           CHAT_EVENT_SINGLE_CHAT_END=4, CHAT_EVENT_CONTINUOUS_CHAT_END=8 };
    unsigned event=CHAT_EVENT_CONTINUOUS_CHAT_START;
    #include "vad_action.inc"
}
static void finish(int allinone_status, char *expression){
    enum { ALLINONE_STATUS_FINISH=1 };
    #define aiha_allinone_req_get_expression(x) (*(x)!=0)
    #include "finish_dispatch.inc"
}
int main(void){
    int failures=0;
    for(int delay=0;delay<=14;delay++){
        actual=motor_state=motor_state_last=MOTOR_STATE_SILENT_ING;
        sent=locked=expression_start_time=0;
        pending=1;
        chat_change_motor_state(MOTOR_STATE_EXPRESSION);
        for(int i=0;i<delay;i++) tick();
        pending=0; actual=MOTOR_STATE_EXPRESSION;
        tick();
        if(sent || actual!=MOTOR_STATE_EXPRESSION){
            printf("FAIL: pickup delay %d ms, stale state sent after first poll\n",delay*10);
            failures++;continue;
        }
        for(int i=0;i<285;i++) tick();
        assert(!sent && locked==1);
        actual=MOTOR_STATE_IDLE; tick();tick();
        assert(!locked && actual==MOTOR_STATE_SILENT_ING && sent==1);
    }
    if(failures) return 1;
    puts("Motor pickup 0..140 ms, hold and release PASS");
    for(int id=1;id<=20;id++){
        poses=pending=0;
        action=id;
        finish(1,"Happy");
        assert(poses==1 && pending && !action && !chat_claim_action(false));
        assert(protected_action);
        vad();
        assert(!pending && !protected_action && motor_state==MOTOR_STATE_SILENT_ING);
        const int interruptions[]={3110,4430,5100};
        for(int k=0;k<3;k++){
            action=id;finish(1,"Happy");
            actual=MOTOR_STATE_EXPRESSION; pending=0; tick();
            for(int ms=10;ms<interruptions[k];ms+=10) tick();
            assert(actual==MOTOR_STATE_EXPRESSION && locked==1);
            vad();
            assert(!protected_action && !locked && actual==MOTOR_STATE_SILENT_ING);
        }
        action=id;finish(1,"Happy");
        actual=MOTOR_STATE_EXPRESSION; pending=0; tick();
        chat_interrupt_expression(&expression_start_time);
        assert(!protected_action && !locked && actual==MOTOR_STATE_SILENT_ING);
        if(id==14) assert(!strcmp(last,"Angry"));
    }
    poses=0;
    finish(0,"Happy");
    finish(1,"unknown");
    assert(!poses);
    for(unsigned i=0;i<sizeof(tag_profiles)/sizeof(tag_profiles[0]);i++){
        char text[80];
        snprintf(text,sizeof text,"  <%s>",tag_profiles[i].name);
        for(unsigned k=1;k<strlen(text);k++){
            char name[256]={0}, part[80]={0};
            memcpy(part,text,k);
            assert(!capture_expression(name,sizeof name,part));
            assert(capture_expression(name,sizeof name,text+k));
            finish(1,name);
            assert(!strcmp(last,tag_profiles[i].name));
        }
    }
    actual=MOTOR_STATE_EXPRESSION; pending=0; tick(); vad();
    assert(!locked && actual==MOTOR_STATE_SILENT_ING);
    puts("20 action IDs: wake and VAD interrupt at 3110/4430/5100 ms and ordinary tag interruption PASS");
    char tiny[5]={0};
    assert(!capture_expression(tiny,sizeof tiny,"<too_long>"));
    assert(!capture_expression(tiny,sizeof tiny,"<>"));
    puts("Final-frame actions, priority, error suppression and split tags PASS");
}
