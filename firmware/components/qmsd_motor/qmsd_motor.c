#include "face_motion.h"
#include "reply_tag.h"
#include "esp_random.h"
#include "eye_gaze.h"
#include "speech_face.h"
#include "listen_rhythm.h"
#include "qmsd_motor.h"
#include "mouth_rhythm.h"
#include "esp_timer.h"
#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "runing_motor.h"
#include <limits.h>

static const char* TAG = "MOTOR";
static uint32_t calculate_duty(uint32_t pulseWidth_us);

static QueueHandle_t servo_ctl_queue = NULL;
static TaskHandle_t servo_task_handle = NULL;

static ledc_channel_config_t ledc_channel[LEDC_PWM_NUMS] = {0};
static DRAM_ATTR Servo_status_t servo_status[LEDC_PWM_NUMS];    //舵机状态结构体
static DRAM_ATTR volatile uint32_t fade_end_count[LEDC_PWM_NUMS];

Step_t expression_init[] = {
    {1100, 180, 0, "expression_reset"}, 
    {1100, 200, 0, "expression_reset"}, 
    {1500, 300, 0, "expression_reset"}, 
    {1500, 300, 0, "expression_reset"}, 
    {1500, 200, 0, "expression_reset"}, 
};

bool motor_initialized = false;

static bool IRAM_ATTR ledc_fade_end_cb(const ledc_cb_param_t *param, void *user_arg)
{
    (void)user_arg;
    if (!param || param->event != LEDC_FADE_END_EVT) {
        return false;
    }
    if (param->channel < LEDC_PWM_NUMS) {
        if (servo_task_handle) {
            BaseType_t hpw = pdFALSE;
            xTaskNotifyFromISR(servo_task_handle, 1UL << param->channel, eSetBits, &hpw);
            if (hpw) {
                portYIELD_FROM_ISR();
            }
        }
    }
    return false;
}

void init_ledc_channels(void)
{
    ledc_channel[0].channel        = LEDC_CHANNEL_0;
    ledc_channel[0].duty           = calculate_duty(1100);
    ledc_channel[0].gpio_num       = LEDC_GPIO_PWM1;
    ledc_channel[0].speed_mode     = LEDC_LOW_SPEED_MODE; 
    ledc_channel[0].intr_type      = LEDC_INTR_FADE_END;
    ledc_channel[0].hpoint         = 0;
    ledc_channel[0].timer_sel      = LEDC_TIMER_0;
    ledc_channel[0].flags.output_invert = 0;

    ledc_channel[1].channel        = LEDC_CHANNEL_1;
    ledc_channel[1].duty           = calculate_duty(1100);
    ledc_channel[1].gpio_num       = LEDC_GPIO_PWM2;
    ledc_channel[1].speed_mode     = LEDC_LOW_SPEED_MODE; 
    ledc_channel[1].intr_type      = LEDC_INTR_FADE_END;
    ledc_channel[1].hpoint         = 0;
    ledc_channel[1].timer_sel      = LEDC_TIMER_0;
    ledc_channel[1].flags.output_invert = 0;

    ledc_channel[2].channel        = LEDC_CHANNEL_2;
    ledc_channel[2].duty           = calculate_duty(1500);
    ledc_channel[2].gpio_num       = LEDC_GPIO_PWM3;
    ledc_channel[2].speed_mode     = LEDC_LOW_SPEED_MODE; 
    ledc_channel[2].intr_type      = LEDC_INTR_FADE_END;
    ledc_channel[2].hpoint         = 0;
    ledc_channel[2].timer_sel      = LEDC_TIMER_0;
    ledc_channel[2].flags.output_invert = 0;


    ledc_channel[3].channel        = LEDC_CHANNEL_3;
    ledc_channel[3].duty           = calculate_duty(1500);
    ledc_channel[3].gpio_num       = LEDC_GPIO_PWM4;
    ledc_channel[3].speed_mode     = LEDC_LOW_SPEED_MODE; 
    ledc_channel[3].intr_type      = LEDC_INTR_FADE_END;
    ledc_channel[3].hpoint         = 0;
    ledc_channel[3].timer_sel      = LEDC_TIMER_0;
    ledc_channel[3].flags.output_invert = 0;

    ledc_channel[4].channel        = LEDC_CHANNEL_4;
    ledc_channel[4].duty           = calculate_duty(1500);
    ledc_channel[4].gpio_num       = LEDC_GPIO_PWM5;
    ledc_channel[4].speed_mode     = LEDC_LOW_SPEED_MODE; 
    ledc_channel[4].intr_type      = LEDC_INTR_FADE_END;
    ledc_channel[4].hpoint         = 0;
    ledc_channel[4].timer_sel      = LEDC_TIMER_0;
    ledc_channel[4].flags.output_invert = 0;

    printf("init_ledc_channels\n");
}


static esp_err_t enqueue_sequence(uint8_t servo_num, const Step_t* steps, uint8_t step_count,
                                  uint8_t start_step, bool reverse, uint8_t loops,
                                  eye_origin_t origin)
{
    ESP_LOGI(TAG, "start_servo_sequence: [%d]", __LINE__);

    // 参数有效性检查
    if (servo_num < 1 || servo_num > LEDC_PWM_NUMS) {
        ESP_LOGE(TAG, "Invalid servo_num: %d", servo_num);
        return ESP_ERR_INVALID_ARG;
    }
    // 添加步骤数校验
    if (step_count == 0 || step_count > 10) 
    {
        ESP_LOGE(TAG, "Invalid step_count: %d", step_count);
        return ESP_ERR_INVALID_ARG;
    }

    // 安全初始化序列
    ServoSequence_t new_seq = {0};
    new_seq.servo_num = servo_num;
    new_seq.eye_origin = origin;
    new_seq.step_count = step_count;
    new_seq.reverse_loop = reverse;
    new_seq.loop_times = loops;
    new_seq.current_step = (start_step < step_count) ? start_step : 0;
    new_seq.direction = 1;
    new_seq.cycle_counter = 0;

    // 复制步骤并验证
    if (steps && step_count > 0) 
    {
        memcpy(new_seq.steps, steps, sizeof(Step_t) * step_count);
    }

    Servo_ctl_t send_msg;
    send_msg.servo_type = SERVO_TYPE_CTL;
    memcpy(&send_msg.sequence, &new_seq, sizeof(ServoSequence_t));

    if(pdTRUE != xQueueSend(servo_ctl_queue, &send_msg, 500 / portTICK_PERIOD_MS))
    {
        ESP_LOGE(TAG, "servo_ctl_queue send failed: %d, %s", __LINE__, __func__);
        return ESP_ERR_TIMEOUT;
    }

    return ESP_OK;
}

esp_err_t start_servo_sequence(uint8_t servo_num, const Step_t* steps, uint8_t step_count,
                               uint8_t start_step, bool reverse, uint8_t loops)
{
    return enqueue_sequence(servo_num, steps, step_count, start_step, reverse, loops, EYE_EXPLICIT);
}

esp_err_t start_brow_ambient(const Step_t steps[2])
{
    return enqueue_sequence(5, steps, 2, 1, true, 1, BROW_AMBIENT);
}

esp_err_t start_corner_ambient(const Step_t steps[2])
{
    return enqueue_sequence(2, steps, 2, 0, true, 1, CORNER_AMBIENT);
}

esp_err_t start_eye_sequence(uint8_t servo_num, const Step_t *steps, eye_origin_t origin)
{
    if (origin == EYE_AMBIENT && (servo_num == 3 || servo_num == 4))
        return enqueue_sequence(servo_num, steps, 2, 1, true, 1, origin);
    return ESP_ERR_INVALID_ARG;
}

esp_err_t stop_servo_sequence(uint8_t servo_num) 
{
    ESP_LOGI(TAG, "stop_servo_sequence: [%d]", __LINE__);

    // 参数有效性检查
    if (servo_num < 1 || servo_num > LEDC_PWM_NUMS) {
        ESP_LOGE(TAG, "Invalid servo_num: %d", servo_num);
        return ESP_ERR_INVALID_ARG;
    }

    // 安全初始化序列
    ServoSequence_t new_seq = {0};
    new_seq.servo_num = servo_num;

    Servo_ctl_t send_msg;
    send_msg.servo_type = SERVO_TYPE_STOP;
    memcpy(&send_msg.sequence, &new_seq, sizeof(ServoSequence_t));

    if(pdTRUE != xQueueSend(servo_ctl_queue, &send_msg, 500 / portTICK_PERIOD_MS))
    {
        ESP_LOGE(TAG, "servo_ctl_queue send failed: %d, %s", __LINE__, __func__);
        return ESP_FAIL;
    }

    return ESP_OK;
}

//复位某个舵机 1~5
esp_err_t reset_servo_sequence(uint8_t servo_num) 
{
    ESP_LOGI(TAG, "reset_servo_sequence: [%d]", __LINE__);
    ESP_LOGI(TAG, "servo_num: [%d]", servo_num);

    // 参数有效性检查
    if (servo_num < 1 || servo_num > LEDC_PWM_NUMS) {
        ESP_LOGE(TAG, "Invalid servo_num: %d", servo_num);
        return ESP_ERR_INVALID_ARG;
    }

    // 安全初始化序列
    ServoSequence_t new_seq = {0};
    new_seq.servo_num = servo_num;
    new_seq.step_count = 1;
    new_seq.reverse_loop = false;
    new_seq.loop_times = 1;
    new_seq.current_step = 0;
    new_seq.direction = 1;
    new_seq.cycle_counter = 0;
    
    memcpy(new_seq.steps, &(expression_init[servo_num-1]), sizeof(Step_t));


    Servo_ctl_t send_msg = {0};
    send_msg.servo_type = SERVO_TYPE_CTL;
    memcpy(&send_msg.sequence, &new_seq, sizeof(ServoSequence_t));

    
    if(pdTRUE != xQueueSend(servo_ctl_queue, &send_msg, 500 / portTICK_PERIOD_MS))
    {
        ESP_LOGE(TAG, "servo_ctl_queue send failed: %d, %s", __LINE__, __func__);
    }

    return ESP_OK;
}


// Called by the audio task. Do not block PCM reception on the servo queue.
static portMUX_TYPE focus_lock = portMUX_INITIALIZER_UNLOCKED;
static doa_gate_t focus;
static gaze_t gaze;

static uint32_t focus_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void gaze_change(gaze_phase_t phase)
{
    portENTER_CRITICAL(&focus_lock);
    gaze_phase(&gaze, phase, focus_ms());
    portEXIT_CRITICAL(&focus_lock);
}

void gaze_listen(void) { gaze_change(GAZE_LISTEN); }
void gaze_request(void) { gaze_change(GAZE_WAIT); }
void gaze_end(void) { gaze_change(GAZE_IDLE); }

void gaze_reply_ready(void)
{
    portENTER_CRITICAL(&focus_lock);
    if (gaze.phase == GAZE_WAIT) gaze.armed = true;
    portEXIT_CRITICAL(&focus_lock);
}

void gaze_audio_start(void)
{
    portENTER_CRITICAL(&focus_lock);
    if (gaze.armed) gaze_phase(&gaze, GAZE_SPEAK, focus_ms());
    portEXIT_CRITICAL(&focus_lock);
}

void doa_vad_start(void)
{
    // Release the old action before ServoCtrl polls this utterance's angle.
    qmsd_motor_interrupt_action();
    portENTER_CRITICAL(&focus_lock);
    doa_begin(&focus, focus_ms());
    unsigned round_id = focus.round;
    if (gaze.phase != GAZE_IDLE) gaze_phase(&gaze, GAZE_LISTEN, focus_ms());
    portEXIT_CRITICAL(&focus_lock);
    ESP_LOGW("doa", "VAD #%u start", round_id);
}

void doa_report_angle(int angle, bool playing)
{
    portENTER_CRITICAL(&focus_lock);
    uint32_t now = focus_ms();
    // A new VAD can precede the force-stop notification during barge-in.
    bool accept = (!playing && gaze.phase != GAZE_SPEAK) ||
                  (focus.awaiting && now - focus.start < DOA_WAIT_MS);
    unsigned round_id = focus.round, elapsed = now - focus.start;
    if (accept) doa_report(&focus, angle, now);
    portEXIT_CRITICAL(&focus_lock);
    ESP_LOGW("doa", "VAD #%u +%u ms angle=%d %s", round_id, elapsed, angle,
             accept ? "queued" : "ignored during playback");
}

bool doa_defer_expression(void)
{
    bool command = qmsd_motor_action_protected();
    portENTER_CRITICAL(&focus_lock);
    uint32_t now = focus_ms();
    bool busy = doa_waiting(&focus, now) || (command && gaze_protected(&gaze, now));
    portEXIT_CRITICAL(&focus_lock);
    return busy;
}

// ServoCtrl is the only writer of actuator state. Process DOA before the
// normal queue, even while the chat task is waiting on a player or expression.
static bool focus_poll(face_input_t *frame, speech_face_t *speech, mr_pose_t pose,
                       const tag_plan_t *plan, bool standalone, bool *show)
{
    const MotorState state = qmsd_motor_get_state();
    const bool command = qmsd_motor_action_protected();
    bool inhibited = qmsd_motor_get_lock_status() || state == MOTOR_STATE_TURN_OFF ||
                     state == MOTOR_STATE_TURN_ON;
    portENTER_CRITICAL(&focus_lock);
    uint32_t now = focus_ms();
    bool holding = gaze_protected(&gaze, now);
    // A fresh utterance may redirect the eyes during the old hold.
    bool blocked = inhibited || command || (holding && !doa_fresh_vad(&focus, now));
    bool rejected = blocked && (focus.pending || focus.awaiting);
    unsigned round_id = focus.round;
    uint16_t previous_anchor = gaze.anchor;
    bool timed_out = focus.awaiting && !focus.pending && now - focus.start >= DOA_REPORT_MS;
    int angle = doa_poll(&focus, now, blocked);
    bool waiting = doa_waiting(&focus, now);
    if (inhibited) gaze = (gaze_t){0};
    if (angle >= 0) gaze_located(&gaze, angle, now);
    gaze_expire(&gaze, now);
    bool active = gaze.phase != GAZE_IDLE;
    frame->now = now;
    frame->smile = (smile_input_t){
        .phase = gaze.phase, .elapsed = now - gaze.since,
        .allowed = !inhibited && (state == MOTOR_STATE_IDLE ||
                   state == MOTOR_STATE_PLAYER_ING || state == MOTOR_STATE_SILENT_ING)
    };
    frame->expression = !inhibited && state == MOTOR_STATE_EXPRESSION;
    frame->cue = FACE_NONE;
    bool manual = gaze.phase == GAZE_SPEAK;
    bool player = state == MOTOR_STATE_PLAYER_ING && gaze.phase == GAZE_IDLE;
    bool reserved = waiting || holding || angle >= 0;
    frame->protected_eyes = reserved;
    gaze_move_t move = {0};
    // 同步情绪表情期间保留有效定位目标，3、4 号只执行表情轨迹。
    static uint16_t pose_x, pose_y, eye_reset;
    static bool sync_eyes;
    *show = standalone ? frame->expression : frame->smile.allowed && tag_visible(*plan, now);
    const bool sync = *show && !standalone && plan->timing == TAG_WITH;
    const bool resume = sync_eyes && !*show && frame->smile.allowed;
    sync_eyes = sync;
    if ((reserved && !sync) || inhibited) pose_x = pose_y = 0;
    if (*show && (sync || !reserved)) {
        eye_reset = plan->reset;
        tag_step_t horizontal = tag_sample(plan, 2, now);
        tag_step_t vertical = tag_sample(plan, 3, now);
        uint16_t x = horizontal.pulse, y = vertical.pulse;
        if (pose_x != x || pose_y != y) {
            pose_x = x;
            pose_y = y;
            move = (gaze_move_t){x, y, horizontal.move > vertical.move ? horizontal.move : vertical.move};
            gaze_settled(&gaze, now);
            gaze.thought = true;
            *speech = (speech_face_t){0};
        }
    } else if (resume) {
        // 即使原定位保护尚未结束，也要从表情恢复到声源。插话时先等新角度。
        pose_x = pose_y = 0;
        if (focus.awaiting && angle < 0) gaze.aim = true;
        else move = (gaze_move_t){gaze.anchor ? gaze.anchor : 1500, 1500, DOA_MOVE_MS};
    } else if (pose_x && !reserved) {
        pose_x = pose_y = 0;
        if (!frame->expression || command)
            move = (gaze_move_t){gaze.anchor ? gaze.anchor : 1500, 1500, eye_reset};
    } else if (frame->smile.allowed && (manual || player)) {
        // A broadcast has no person to look back at. Keep its anchor centred.
        uint16_t anchor = manual && gaze.anchor ? gaze.anchor : 1500;
        move = speech_face_tick(speech, frame, pose, anchor, manual, reserved, &gaze.views);
        if (speech->active) {
            gaze.aim = gaze.aside = gaze.thinking = false;
            gaze.offset = manual && speech->away;
        }
        active = true;
    } else {
        bool release_player = speech->active && speech->away && !speech->manual &&
                              !active && !reserved && frame->smile.allowed;
        if (speech->active && speech->away && speech->manual) gaze.aim = true;
        *speech = (speech_face_t){0};
        // Cancel a look-away on barge-in even while a new angle is pending.
        bool interrupt = gaze.phase == GAZE_LISTEN && gaze.aim && gaze.offset &&
                         waiting && !holding && angle < 0 && frame->smile.allowed;
        bool was_aside = gaze.aside;
        move = release_player ? (gaze_move_t){1500, 1500, 190} :
               gaze_tick(&gaze, now, (reserved && !interrupt) || !frame->smile.allowed);
        frame->cue = face_cue(&gaze, angle >= 0, move.ms != 0);
        if (was_aside && move.ms && !gaze.offset) frame->cue = FACE_RETURN;
    }
    portEXIT_CRITICAL(&focus_lock);
    if (rejected) ESP_LOGW("doa", "VAD #%u ignored: %s", round_id, inhibited ? "motor lock/power" : "hold");
    else if (timed_out) ESP_LOGW("doa", "VAD #%u no angle within %d ms", round_id, DOA_REPORT_MS);
    if (sync && angle >= 0) {
        ESP_LOGW("doa", "VAD #%u saved angle=%d during synchronous expression", round_id, angle);
    } else if (angle >= 0) {
        move = (gaze_move_t){doa_pulse_us(angle), 1500, DOA_MOVE_MS};
        ESP_LOGW("doa", "VAD #%u applied angle=%d pulse=%u same_anchor=%d", round_id, angle, (unsigned)move.x, previous_anchor == move.x);
    }
    if (!move.ms) return !inhibited && (*show || (active && !frame->expression) || waiting || holding);
    for (int i = 2; i <= 3; ++i) {
        bool locate = i == 2 && angle >= 0 && !sync;
        servo_status[i].sequence = (ServoSequence_t){
            .servo_num = i + 1, .eye_origin = locate ? EYE_DOA : EYE_GAZE,
            .step_count = 1, .direction = 1, .loop_times = 1,
            .steps = {{i == 2 ? move.x : move.y, move.ms, locate ? DOA_HOLD_MS : 0, "gaze"}}
        };
    }
    ESP_LOGI("doa", "gaze x=%u y=%u ms=%u", move.x, move.y, move.ms);
    return true;
}


static portMUX_TYPE tag_lock = portMUX_INITIALIZER_UNLOCKED;
static tag_plan_t reply, standalone_pose;

tag_plan_t face_plan(const char *name, bool standalone)
{
    return motion_pick(name, standalone, esp_random());
}

void standalone_pose_set(tag_plan_t pose)
{
    portENTER_CRITICAL(&tag_lock);
    pose.start = focus_ms();
    standalone_pose = pose;
    portEXIT_CRITICAL(&tag_lock);
}

void reply_tag_arm(const char *name)
{
    tag_plan_t next = name ? face_plan(name, false) : (tag_plan_t){0};
    portENTER_CRITICAL(&tag_lock);
    reply = next;
    portEXIT_CRITICAL(&tag_lock);
    if (next.pending) ESP_LOGI("reply_tag", "phase=%u variant=%u strength=%u speed=%u hold=%u duration=%u",
        next.timing, next.variant, next.strength, next.speed, next.hold, next.duration);
}

void reply_tag_cancel(void) { reply_tag_arm(NULL); }

bool reply_tag_active(void)
{
    portENTER_CRITICAL(&tag_lock);
    bool active = tag_visible(reply, focus_ms()) || (reply.playing && reply.timing == TAG_AFTER &&
                  focus_ms() - reply.start < 120000);
    portEXIT_CRITICAL(&tag_lock);
    return active;
}

bool reply_tag_ready(void)
{
    portENTER_CRITICAL(&tag_lock);
    bool ready = tag_allow_audio(&reply, focus_ms());
    portEXIT_CRITICAL(&tag_lock);
    return ready;
}

void reply_tag_finish(void)
{
    portENTER_CRITICAL(&tag_lock);
    if (reply.playing) reply.drained = true;
    portEXIT_CRITICAL(&tag_lock);
}

void reply_tag_idle(void)
{
    portENTER_CRITICAL(&tag_lock);
    tag_idle(&reply, focus_ms());
    portEXIT_CRITICAL(&tag_lock);
}

// 眨眼只占用 5 号。普通动作不抢占、不积压，保留电源和复位控制。
static bool blink_blocks_control(const ServoSequence_t *seq)
{
    if (!seq->listen_blink) return false;
    MotorState state = qmsd_motor_get_state();
    return state != MOTOR_STATE_TURN_ON && state != MOTOR_STATE_TURN_OFF &&
           state != MOTOR_STATE_RESET_ALL_MOTOR && state != MOTOR_STATE_SLEEP_ING;
}

// Only ServoCtrl writes these channels. Explicit commands always take precedence.
static void tag_channel(unsigned number, uint16_t pulse, uint16_t move)
{
    ServoSequence_t *seq = &servo_status[number-1].sequence;
    if (seq->listen_blink) return;
    if (servo_status[number-1].need_clear || (seq->step_count && seq->eye_origin == EYE_EXPLICIT)) return;
    if (pulse && seq->eye_origin == REPLY_TAG && seq->step_count && seq->steps[0].target_pulse == pulse) return;
    if (!pulse && seq->eye_origin != REPLY_TAG) return;
    uint16_t rest = number <= 2 ? 1100 : 1500;
    *seq = (ServoSequence_t){
        .servo_num=number, .eye_origin=pulse ? REPLY_TAG : (number == 1 ? JAW_RETURN : EYE_EXPLICIT),
        .step_count=1, .direction=1, .loop_times=1,
        .steps={{pulse ? pulse : rest, move,
                 pulse ? 6000 : 0, "reply_tag"}}
    };
}

static void apply_tag_channels(const tag_plan_t *plan, bool show, uint32_t now)
{
    static uint16_t reset_ms;
    static bool was_sync;
    bool sync = show && plan->timing == TAG_WITH;
    bool release_sync = was_sync && !show;
    was_sync = sync;
    if (show) reset_ms = plan->reset;
    static const unsigned channels[] = {1, 2, 5};
    for (unsigned i=0; i<3; ++i) {
        unsigned number = channels[i];
        if (number == 1 && sync) {
            // 只释放上一次标签遗留的嘴部动作，不发形成、保持或复位脉宽。
            ServoSequence_t *jaw = &servo_status[0].sequence;
            if (jaw->eye_origin == REPLY_TAG || jaw->eye_origin == JAW_RETURN) {
                *jaw = (ServoSequence_t){0};
                servo_status[0].is_busy = false;
            }
            continue;
        }
        tag_step_t step = show ? tag_sample(plan, number-1, now) : (tag_step_t){0};
        ServoSequence_t *seq = &servo_status[number-1].sequence;
        bool handover = release_sync && number != 1 && seq->eye_origin == REPLY_TAG;
        tag_channel(number, step.pulse, step.pulse ? step.move : reset_ms);
        // 回中仅作兜底，允许嘴角和眼皮在本帧直接接回正常算法。
        if (handover && seq->eye_origin == EYE_EXPLICIT)
            seq->eye_origin = number == 2 ? CORNER_SMILE : BROW_FACE;
    }
}

// ServoCtrl owns channel 5. Only replace a listening pose at the
// boundary before its return step. A blink group must reopen completely.
static void apply_listen_brow(ServoSequence_t *seq, face_input_t frame, bool stopped)
{
    if (servo_status[4].need_clear || stopped) return;
    // 单眨也是两步，不能在第二步睁眼前按普通姿态的保持结束处理。
    if (seq->listen_blink) return;
    bool owned = seq->step_count && seq->eye_origin == BROW_LISTEN;
    if (!frame.smile.allowed || frame.smile.phase == GAZE_IDLE ||
        frame.smile.phase == GAZE_SPEAK ||
        qmsd_motor_get_state() == MOTOR_STATE_PLAYER_ING) {
        if (owned) {
            *seq = (ServoSequence_t){
                .servo_num=5, .eye_origin=BROW_FACE, .direction=1, .loop_times=1,
                .step_count=1, .steps={{1500,180,0,"ListenRest"}}
            };
        }
        return;
    }
    bool held = owned && seq->step_count == 2 && seq->current_step == 1 &&
                !seq->is_transitioning;
    if (seq->step_count && !held && seq->eye_origin != BROW_AMBIENT &&
        seq->eye_origin != BROW_FACE) return;
    if (!held && (frame.smile.phase != GAZE_LISTEN || !listen_active())) return;
    listen_move_t mv = listen_take(held, 0);
    if (mv.kind == LN_NONE) return;

    *seq = (ServoSequence_t){
        .servo_num=5, .eye_origin=BROW_LISTEN, .direction=1, .loop_times=1,
        .listen_blink=mv.kind == LN_PAUSE
    };
    unsigned count = mv.kind == LN_PAUSE ? mv.blinks : 1;
    for (unsigned i=0; i<count; ++i) {
        seq->steps[seq->step_count++] = (Step_t){mv.pulse,mv.out,mv.hold,"ListenBrow"};
        seq->steps[seq->step_count++] = (Step_t){1500,mv.back,mv.open_hold,"ListenRest"};
    }
}

static void servo_sequence_task(void* arg) 
{
    static Servo_ctl_t rev_msg = {0};
    smile_state_t smile = {0};
    mr_pose_t applied_jaw = MR_CLOSED;
    face_state_t face = {0};
    speech_face_t speech = {0};
    uint32_t mouth_applied = 0;
    int64_t mouth_ready_us = 0;
#ifdef CONFIG_MOUTH_LAB
    esp_log_level_set("jaw_lab", ESP_LOG_INFO);
    uint32_t last_blocked = 0;
#endif
    
    while (1) 
    {
        uint32_t pending = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &pending, 0) == pdTRUE) {
            for (int i = 0; i < LEDC_PWM_NUMS; i++) {
                if (pending & (1UL << i)) {
                    servo_status[i].fade_active = false;
                    fade_end_count[i]++;
                }
            }
        }
        uint32_t revision;
        bool urgent;
        mr_pose_t pose;
        const int64_t now_us = esp_timer_get_time();
        face_audio_t audio;
        const bool target = mouth_rhythm_poll(now_us, &revision, &pose, &urgent, &audio);
        face_input_t frame = {
            .event = audio.event, .generation = audio.generation,
            .blink_ready = !face.stopped && !face.second_blink &&
                (uint32_t)(now_us / 1000) - face.last_blink >= BLINK_MIN_MS &&
                !(servo_status[4].sequence.step_count &&
                  servo_status[4].sequence.eye_origin == EYE_EXPLICIT)
        };
        portENTER_CRITICAL(&tag_lock);
        bool standalone = standalone_pose.pending;
        tag_plan_t plan = standalone ? standalone_pose :
            tag_visual_plan(&reply, servo_status[4].sequence.listen_blink, focus_ms());
        portEXIT_CRITICAL(&tag_lock);
        bool show;
        const bool reserving_eyes = focus_poll(&frame, &speech, audio.pose, &plan, standalone, &show);
        smile_input_t input = frame.smile;
        // 处理队列消息
        if (xQueueReceive(servo_ctl_queue, &rev_msg, 0) == pdTRUE) 
        {
            ServoSequence_t* seq = &rev_msg.sequence;
            uint8_t servo_num = seq->servo_num;         // 舵机编号（1~5）
            uint8_t ch_index = servo_num - 1;
            Servo_status_t* status = &servo_status[ch_index];

            switch (rev_msg.servo_type)
            {
            case SERVO_TYPE_STOP:
                if (servo_num == 2 || servo_num == 5) reply_tag_cancel();
                if (servo_num == 5) face = (face_state_t){.stopped = true};
                if (servo_num == 2) smile = (smile_state_t){.stopped = true};
                if (servo_num == 3 || servo_num == 4) {
                    portENTER_CRITICAL(&focus_lock);
                    speech = (speech_face_t){.stopped = true};
                    gaze = (gaze_t){0};
                    focus = (doa_gate_t){0};
                    portEXIT_CRITICAL(&focus_lock);
                }
                status->need_clear = true;
                break;

            case SERVO_TYPE_RESET:
            case SERVO_TYPE_CTL:
                if (servo_num == 5) {
                    if (rev_msg.servo_type == SERVO_TYPE_CTL && blink_blocks_control(&status->sequence)) break;
                    if (seq->eye_origin == BROW_AMBIENT &&
                        (input.phase != GAZE_IDLE || face.brow ||
                         status->sequence.eye_origin == BROW_FACE ||
                         status->sequence.eye_origin == BROW_LISTEN || listen_active())) break;
                    face.brow = 0;
                }
                if (servo_num == 2) {
                    if (seq->eye_origin == CORNER_AMBIENT &&
                        (input.phase != GAZE_IDLE || smile.target ||
                         status->sequence.eye_origin == CORNER_SMILE)) break;
                    smile.target = 0; // Explicit expression or reset owns this channel.
                }
                if (servo_num == 3 || servo_num == 4) {
                    const ServoSequence_t *x = &servo_status[2].sequence;
                    if (x->step_count && doa_blocks(servo_num, x->eye_origin,
                            x->is_transitioning, xTaskGetTickCount(), x->step_start_tick,
                            pdMS_TO_TICKS(x->steps[0].transition_time + x->steps[0].hold_time))) {
                        break; // Discard only this message, never skip mouth processing.
                    }
                    if (reserving_eyes) break;
                }
                memcpy(&status->sequence, &rev_msg.sequence, sizeof(ServoSequence_t));
                break;

            default:
                break;
            }
        }

        apply_tag_channels(&plan, show, frame.now);
        if (show) {
            smile.target = 0;
            face.brow = 0;
        }
        ServoSequence_t *brow = &servo_status[4].sequence;
        if (!show) apply_listen_brow(brow, frame, face.stopped);
        // 计入自然眨眼间隔，避免整组结束后紧接着补一次自动眨眼。
        if (brow->listen_blink) face.last_blink = frame.now;
        bool explicit_brow = show || (brow->step_count &&
            (brow->eye_origin == EYE_EXPLICIT || brow->eye_origin == BROW_LISTEN));
        face_move_t expression = face_tick(&face, frame, audio.pose != MR_CLOSED, explicit_brow);
        if (expression.ms) {
            *brow = (ServoSequence_t){
                .servo_num = 5, .eye_origin = BROW_FACE,
                .step_count = 1, .direction = 1, .loop_times = 1,
                .steps = {{expression.brow, expression.ms, 0, "dialogue_brow"}}
            };
        }
        // Only the automatic post-tag return may yield to incoming speech.
        if (target && pose != MR_CLOSED && !servo_status[0].need_clear &&
            servo_status[0].sequence.eye_origin == JAW_RETURN) {
            servo_status[0].sequence = (ServoSequence_t){0};
            servo_status[0].is_busy = false;
        }
        // A one-step jaw command still owns the resting PWM after its fade ends.
        const bool explicit_mouth = (frame.expression && qmsd_motor_action_protected()) ||
                                    servo_status[0].sequence.step_count ||
                                    servo_status[0].need_clear;
        if (explicit_mouth) {
            applied_jaw = MR_CLOSED;
            // Explicit expressions and power actions retain ownership.
            if (pose != MR_CLOSED) mouth_applied = 0;
            else if (target) mouth_applied = revision;
#ifdef CONFIG_MOUTH_LAB
            if (target && last_blocked != revision) {
                ESP_LOGI("jaw_lab", "blocked rev=%u pose=%d", (unsigned)revision, (int)pose);
                last_blocked = revision;
            }
#endif
        } else if (target && revision != mouth_applied &&
                   mr_can_move(pose, urgent, now_us, mouth_ready_us)) {
            const int ms = mr_move_ms(pose);
            const uint16_t pulse = mouth_rhythm_pulse(pose);
            if (user_set_fade_with_time(ledc_channel[0].speed_mode, 0, pulse, ms,
                                        LEDC_FADE_NO_WAIT) == ESP_OK) {
                mouth_applied = revision;
                applied_jaw = pose;
                mouth_ready_us = now_us + ms * 1000;
#ifdef CONFIG_MOUTH_LAB
                ESP_LOGI("jaw_lab", "t=%lld rev=%u pose=%d pulse=%u fade_ms=%d",
                         (long long)now_us, (unsigned)revision, (int)pose, (unsigned)pulse, ms);
#endif
            }
        }

        input.now = frame.now;
        input.generation = audio.generation;
        input.jaw = applied_jaw;
        if (input.phase == GAZE_IDLE && applied_jaw != MR_CLOSED &&
            qmsd_motor_get_state() == MOTOR_STATE_PLAYER_ING) input.phase = GAZE_SPEAK;
        ServoSequence_t *corner = &servo_status[1].sequence;
        bool explicit_corner = show || (corner->step_count && corner->eye_origin == EYE_EXPLICIT);
        smile_move_t move = smile_tick(&smile, input, explicit_corner || explicit_mouth);
        if (move.ms) {
            *corner = (ServoSequence_t){
                .servo_num = 2, .eye_origin = CORNER_SMILE,
                .step_count = 1, .direction = 1, .loop_times = 1,
                .steps = {{move.pulse, move.ms, 0, "dialogue_smile"}}
            };
        }

        // 遍历所有舵机通道
        for (int i = 0; i < LEDC_PWM_NUMS; i++) 
        {
            // 获取当前舵机状态指针
            Servo_status_t* status = &servo_status[i];
            ServoSequence_t* seq = &status->sequence;
            uint8_t servo_num = i + 1;         // 舵机编号（1~5）
            uint8_t ch_index = servo_num - 1;

            if (status->need_clear) 
            {
                printf("need_clear\n");
                status->is_busy = false;
                status->need_clear = false;
                memset(&status->sequence, 0, sizeof(ServoSequence_t));
                
                if (status->fade_active) {
                    ledc_fade_stop(ledc_channel[ch_index].speed_mode, ch_index);
                    status->fade_active = false;
                }
                ledc_stop(ledc_channel[ch_index].speed_mode, ch_index, 0); // 二次确认硬件停止
                status->just_stopped = true;
                continue;
            }

            // Phase 1: 检查是否有有效动作序列
            if (seq->step_count == 0) 
            {
                continue;
            }
            
            // Allow an in-flight fade to settle, but do not start the next
            // eye step while the speech front end is acquiring an angle.
            if (reserving_eyes && (servo_num == 3 || servo_num == 4) &&
                seq->eye_origin != EYE_DOA && seq->eye_origin != EYE_GAZE && !seq->is_transitioning) continue;

            // Phase 2: 步骤状态管理
            Step_t* step = &(seq->steps[seq->current_step]);
            
            //处理步骤转换
            if (!seq->is_transitioning) 
            {
                ESP_LOGI(TAG, "step->target_pulse:%d", step->target_pulse);
                if (user_set_fade_with_time(ledc_channel[ch_index].speed_mode, ch_index,
                                            step->target_pulse, step->transition_time,
                                            LEDC_FADE_NO_WAIT) == ESP_OK) {
                    seq->is_transitioning = true;
                    seq->step_start_tick = xTaskGetTickCount();
                    status->is_busy = true;
                    if (seq->eye_origin == EYE_DOA) {
                        ESP_LOGW("doa", "DOA focus pulse=%u move_ms=%u hold_ms=%u",
                                 (unsigned)step->target_pulse, (unsigned)step->transition_time,
                                 (unsigned)step->hold_time);
                    }
                }else {
                    if (seq->eye_origin == EYE_DOA) {
                        memset(seq, 0, sizeof(*seq));
                        status->is_busy = false;
                        ESP_LOGE(TAG, "DOA fade failed; released focus");
                        continue;
                    }
                    ESP_LOGE(TAG, "Servo%d fade failed", servo_num);
                }
            }

            // 检查步骤完成
            uint32_t elapsed = xTaskGetTickCount() - seq->step_start_tick;
            uint32_t wait_time = pdMS_TO_TICKS(step->transition_time + step->hold_time);

            if (elapsed >= wait_time) 
            {
                status->is_busy = false;
                seq->is_transitioning = false;

                // 更新步骤索引
                int new_step = seq->current_step + seq->direction;
                // 边界处理
                if (new_step >= seq->step_count || new_step < 0) 
                {
                    if (seq->reverse_loop) 
                    {
                        // 反向循环：反转方向并计算新位置
                        seq->direction *= -1;
                        new_step = seq->current_step + seq->direction;
                        new_step = (new_step < 0) ? 0 : (new_step >= seq->step_count) ? seq->step_count-1 : new_step;
                        // 完整周期计数（两次越界=1周期）
                        if ((++seq->cycle_counter % 2) == 0 && seq->loop_times > 0) 
                        {
                            if (--seq->loop_times == 0) 
                            {
                                memset(seq, 0, sizeof(ServoSequence_t));
                                continue;
                            }
                        }
                    } 
                    else 
                    {
                        // 正向循环：重置到起点
                        new_step = (seq->direction > 0) ? 0 : (seq->step_count - 1);
                        if (seq->loop_times > 0) 
                        {
                            if (--seq->loop_times == 0) 
                            {
                                memset(seq, 0, sizeof(ServoSequence_t));
                                continue;
                            }
                        }
                    }
                }
                
                // 限制索引范围
                seq->current_step = (new_step >= seq->step_count) ? seq->step_count -1 : 
                                                                    (new_step < 0) ? 0 : new_step;
            }
        }

        // 精确周期控制（10ms调度周期）
        vTaskDelay(10 / portTICK_PERIOD_MS);
    }
}

static uint32_t calculate_duty(uint32_t pulseWidth_us)
{
    // 计算占空比数值（扩大分子避免除法截断）
    uint64_t numerator = (uint64_t)pulseWidth_us * LEDC_FREQUENCY * ((1 << LEDC_TIMER_13_BIT)-1);
    uint32_t duty = (uint32_t)(numerator / 1e6);
    
    // printf("duty = %lu\n", duty);
    // 限制范围（0~8191）
    return (duty > 8191) ? 8191 : duty;

}


esp_err_t user_set_fade_with_time(ledc_mode_t speed_mode, ledc_channel_t channel, 
    uint32_t pulseWidth, int max_fade_time_ms,
    ledc_fade_mode_t fade_mode)
{
    uint32_t fade_duty = calculate_duty(pulseWidth);

    // 检查应用层的fade状态，避免重复调用ledc_fade_stop
    Servo_status_t* status = &servo_status[channel];
    
    if (status->fade_active && !status->just_stopped) {
        // fade正在激活且没有刚刚停止过，需要先停止
        ledc_fade_stop(speed_mode, channel);
    }
    
    // 设置新的fade
    if(ESP_OK != ledc_set_fade_with_time(speed_mode, channel, fade_duty, max_fade_time_ms))
        return ESP_FAIL;
        
    if(ESP_OK != ledc_fade_start(speed_mode, channel, fade_mode))
        return ESP_FAIL;

    // 更新状态
    status->fade_active = true;
    status->just_stopped = false;

    return ESP_OK;
}

void qmsd_motor_init(void)
{
    if (motor_initialized) {
        ESP_LOGW(TAG, "Motor already initialized, skipping");
        return;
    }
    
    ESP_LOGI(TAG, "qmsd_motor_init");
    esp_log_level_set(TAG, ESP_LOG_ERROR);
    esp_log_level_set("doa", ESP_LOG_INFO);

    servo_ctl_queue = xQueueCreate(32, sizeof(Servo_ctl_t));
    if(!servo_ctl_queue)
    {
        ESP_LOGE(TAG, "not enough memory: %d, %s", __LINE__, __func__);
        return;
    }
    init_ledc_channels();
    // 1. 配置定时器
    ledc_timer_config_t timer_cfg = {
        .speed_mode       = LEDC_LOW_SPEED_MODE,
        .timer_num        = LEDC_TIMER_0,
        .duty_resolution  = LEDC_TIMER_13_BIT,
        .freq_hz          = LEDC_FREQUENCY,       //频率 f
        .clk_cfg          = LEDC_AUTO_CLK
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer_cfg));

    // Set LED Controller with previously prepared configuration
    for (int ch = 0; ch < LEDC_PWM_NUMS; ch++) {
        ESP_ERROR_CHECK(ledc_channel_config(&ledc_channel[ch]));
    }

    // Initialize fade service.
    ledc_fade_func_install(0);

    ledc_cbs_t ledc_cbs = {
        .fade_cb = ledc_fade_end_cb,
    };
    for (int ch = 0; ch < LEDC_PWM_NUMS; ch++) {
        esp_err_t err = ledc_cb_register(ledc_channel[ch].speed_mode, ledc_channel[ch].channel, &ledc_cbs, NULL);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "ledc_cb_register failed ch=%d err=%d", ch, (int)err);
        }
    }

    for (int ch = 0; ch < LEDC_PWM_NUMS; ch++) 
    {
        servo_status[ch].is_busy = false;
        memset(&servo_status[ch].sequence, 0, sizeof(ServoSequence_t));
    }
    
    xTaskCreate(servo_sequence_task, "ServoCtrl", 4096, NULL, configMAX_PRIORITIES-3, &servo_task_handle);

// 例子：
    qmsd_runing_motor_init();
    motor_initialized = true;
//设置系统状态 两种方式 具体状态参考 MotorState

}
