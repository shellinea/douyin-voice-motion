#include "qmsd_motor.h"
#include "mouth_rhythm.h"
#include "listen_rhythm.h"
#include "brow_rhythm.h"
#include "esp_timer.h"
#include "esp_random.h"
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

esp_err_t start_eye_sequence(uint8_t servo_num, const Step_t *steps, eye_origin_t origin)
{
    if (origin == EYE_AMBIENT && (servo_num == 3 || servo_num == 4 || servo_num == 5))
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

static uint32_t focus_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void doa_vad_start(void)
{
    portENTER_CRITICAL(&focus_lock);
    doa_begin(&focus, focus_ms());
    portEXIT_CRITICAL(&focus_lock);
}

void doa_report_angle(int angle)
{
    portENTER_CRITICAL(&focus_lock);
    doa_report(&focus, angle, focus_ms());
    portEXIT_CRITICAL(&focus_lock);
}

bool doa_defer_expression(void)
{
    portENTER_CRITICAL(&focus_lock);
    bool busy = doa_waiting(&focus, focus_ms());
    portEXIT_CRITICAL(&focus_lock);
    return busy;
}

// ServoCtrl is the only writer of actuator state. Process DOA before the
// normal queue, even while the chat task is waiting on a player or expression.
static bool focus_poll(void)
{
    const MotorState state = qmsd_motor_get_state();
    bool inhibited = qmsd_motor_get_lock_status() || state == MOTOR_STATE_TURN_OFF ||
                     state == MOTOR_STATE_TURN_ON;
    ServoSequence_t *x = &servo_status[2].sequence;
    bool holding = x->step_count && doa_blocks(3, x->eye_origin, x->is_transitioning,
        xTaskGetTickCount(), x->step_start_tick, pdMS_TO_TICKS(DOA_MOVE_MS + DOA_HOLD_MS));
    portENTER_CRITICAL(&focus_lock);
    uint32_t now = focus_ms();
    bool dropped = focus.pending && (inhibited || holding);
    bool timed_out = focus.awaiting && !focus.pending && now - focus.start >= DOA_WAIT_MS;
    int angle = doa_poll(&focus, now, inhibited || holding);
    bool waiting = doa_waiting(&focus, now);
    portEXIT_CRITICAL(&focus_lock);
    if (dropped) ESP_LOGI("doa", "skip: %s", inhibited ? "power/lock" : "hold");
    if (timed_out) ESP_LOGI("doa", "VAD wait expired without angle");
    if (angle < 0) return waiting && !inhibited;
    uint16_t pulse = doa_pulse_us(angle);
    Servo_status_t *y = &servo_status[3];
    if (y->fade_active) {
        ledc_fade_stop(ledc_channel[3].speed_mode, 3);
        y->fade_active = false;
    }
    memset(&y->sequence, 0, sizeof(y->sequence));
    y->is_busy = false;
    *x = (ServoSequence_t){
        .servo_num = 3, .eye_origin = EYE_DOA, .step_count = 1,
        .direction = 1, .loop_times = 1,
        .steps = {{pulse, DOA_MOVE_MS, DOA_HOLD_MS, "wise"}}
    };
    ESP_LOGI("doa", "angle=%d pulse=%u", angle, (unsigned)pulse);
    return true;
}

/* ServoCtrl only, after queued commands. A user expression, reset or stop
 * always wins. Both gestures are one-shot sequences ending at neutral. */
static void apply_speech_brow(int64_t now_us)
{
    static brow_guard_t guard;
    brow_kind_t kind = brow_take(now_us);
    if (!kind) return;
    Servo_status_t *s = &servo_status[4];
    MotorState state = qmsd_motor_get_state();
    bool tail = brow_is_blink(kind) &&
                (state == MOTOR_STATE_SILENT_ING || state == MOTOR_STATE_IDLE) &&
                brow_owns_tail(now_us);
    if (s->need_clear || s->sequence.step_count || qmsd_motor_get_lock_status() ||
        (state != MOTOR_STATE_PLAYER_ING && !tail) || !brow_allowed(&guard, kind, now_us))
        return;

    /* No rand() here: keep the jaw's random stream independent. */
    brow_move_t mv = brow_pick(kind, esp_random());
    if (!mv.pulse) return;
    s->sequence = (ServoSequence_t){
        .servo_num = 5, .step_count = 2, .direction = 1, .loop_times = 1,
        .steps = {
            {mv.pulse, mv.out_ms, mv.hold_ms, mv.pulse < BR_REST ? "SpeechBlink" : "SpeechBrow"},
            {BR_REST, mv.back_ms, 0, "SpeechRest"}
        }
    };
    brow_commit(&guard, kind, now_us, mv);
#ifdef CONFIG_MOUTH_LAB
    ESP_LOGI("jaw_lab", "brow t=%lld cue=%d pulse=%u out=%u hold=%u back=%u",
             (long long)now_us, (int)kind, (unsigned)mv.pulse, (unsigned)mv.out_ms,
             (unsigned)mv.hold_ms, (unsigned)mv.back_ms);
#endif
}

/* Only ServoCtrl writes channel 5. Never replace a manual or playback motion. */
static const char listen_owner[] = "ListenBrow";
static void apply_listen_brow(void)
{
    Servo_status_t *s = &servo_status[4];
    ServoSequence_t *seq = &s->sequence;
    MotorState state = qmsd_motor_get_state();
    if (s->need_clear || qmsd_motor_get_lock_status() ||
        (state != MOTOR_STATE_SILENT_ING && state != MOTOR_STATE_IDLE)) return;

    /* Holds and blink groups are indivisible. Only the unused neutral
     * fallback after a completed hold can give way to a fresh pose.
     * Do not use is_busy: it is false between steps of a blink group. */
    bool held = seq->step_count == 2 && seq->steps[0].name == listen_owner &&
                seq->current_step == 1 && !seq->is_transitioning;
    if (seq->step_count && seq->eye_origin != EYE_AMBIENT && !held) return;
    if (!held && !listen_active()) return;
    listen_move_t mv = listen_take(held, 0);
    if (mv.kind == LN_NONE) return;

    *seq = (ServoSequence_t){.servo_num=5, .direction=1, .loop_times=1};
    if (mv.kind == LN_PAUSE) {
        /* 4 or 6 steps fit in ServoSequence_t.steps[10]. */
        for (unsigned i=0; i<mv.blinks; ++i) {
            seq->steps[seq->step_count++] = (Step_t){mv.pulse,mv.out,mv.hold,listen_owner};
            seq->steps[seq->step_count++] = (Step_t){BR_REST,mv.back,mv.open_hold,"ListenOpen"};
        }
    } else {
        seq->step_count = 2;
        seq->steps[0] = (Step_t){mv.pulse,mv.out,mv.hold,listen_owner};
        seq->steps[1] = (Step_t){BR_REST,mv.back,0,"ListenRest"};
    }
#ifdef CONFIG_MOUTH_LAB
    const char *kind = mv.kind == LN_PAUSE ? "PAUSE" : mv.kind == LN_HIGH ? "HIGH" : "NORMAL";
    ESP_LOGI("jaw_lab", "listen flags=0x%x pose=%s pulse=%u hold=%u blinks=%u",
             (unsigned)mv.kind, kind, (unsigned)mv.pulse, (unsigned)mv.hold, (unsigned)mv.blinks);
#endif
}

static void servo_sequence_task(void* arg) 
{
    static Servo_ctl_t rev_msg = {0};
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
        const bool reserving_eyes = focus_poll();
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
                status->need_clear = true;
                break;

            case SERVO_TYPE_RESET:
            case SERVO_TYPE_CTL:
                /* A queued idle blink may have raced the first PCM block. */
                if (servo_num == 5 && seq->eye_origin == EYE_AMBIENT &&
                    (listen_active() || status->sequence.step_count)) break;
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

        uint32_t revision;
        bool urgent;
        mr_pose_t pose;
        const int64_t now_us = esp_timer_get_time();
        const bool target = mouth_rhythm_target(now_us, &revision, &pose, &urgent);
        const bool explicit_mouth = servo_status[0].sequence.step_count ||
                                    servo_status[0].need_clear;
        if (explicit_mouth) {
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
                   (urgent || now_us >= mouth_ready_us)) {
            const int ms = mr_move_ms(pose);
            const uint16_t pulse = mouth_rhythm_pulse(pose);
            if (user_set_fade_with_time(ledc_channel[0].speed_mode, 0, pulse, ms,
                                        LEDC_FADE_NO_WAIT) == ESP_OK) {
                mouth_applied = revision;
                mouth_ready_us = now_us + ms * 1000;
#ifdef CONFIG_MOUTH_LAB
                ESP_LOGI("jaw_lab", "t=%lld rev=%u pose=%d pulse=%u fade_ms=%d",
                         (long long)now_us, (unsigned)revision, (int)pose, (unsigned)pulse, ms);
#endif
            }
        }

        apply_listen_brow();
        apply_speech_brow(now_us);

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
                seq->eye_origin != EYE_DOA && !seq->is_transitioning) continue;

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
#ifdef CONFIG_MOUTH_LAB
                    if (servo_num == 5 && seq->steps[0].name == listen_owner) {
                        ESP_LOGI("jaw_lab", "listen applied t=%lld step=%u/%u pulse=%u move=%u hold=%u",
                                 (long long)now_us, (unsigned)seq->current_step+1,
                                 (unsigned)seq->step_count, (unsigned)step->target_pulse,
                                 (unsigned)step->transition_time, (unsigned)step->hold_time);
                    }
#endif
                    if (seq->eye_origin == EYE_DOA) {
                        ESP_LOGI("doa", "DOA focus pulse=%u move_ms=%u hold_ms=%u",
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
