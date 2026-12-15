/*--------------------------------------------------*/
/* runing_motor.c */
#include "runing_motor.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_random.h"
#include "esp_log.h"
#include "stdbool.h"

#define MOTOR_QUEUE_SIZE 16
#define UPDATE_INTERVAL_MS 30
#define TAG "motor"

/* 状态控制结构体 */
typedef struct {
    volatile MotorState current_state;   /* 当前系统状态 */
    volatile MotorState previous_state;  /* 上一次系统状态 */
    uint32_t state_entry_tick;           /* 进入状态前系统tick */
    bool state_changed;                  /* 状态是否已变化（用于避免重复检测） */
    bool state_finished;                  /* 状态是否已执行（用于避免重复检测） */

    bool lock_status;                           /* 是否禁止电机动作 */
    struct {
        const char* name;   /* 表情名字 */
        uint32_t duration;  /* 表情持续时长 */
        uint8_t index;      /* 表情数组下标 */
        uint8_t is_start;   /* 表情是否开始执行 */
    } expression;

    struct {
        bool first_call;             /* 第一次进入 */
        uint32_t servo2_last;        /* 2号舵机最后操作时间 */
        uint32_t servo5_last;        /* 5号舵机最后操作时间 */
        uint32_t servo2_interval;    /* 2号舵机操作间隔 */
        uint32_t servo5_interval;    /* 5号舵机操作间隔 */
        uint32_t servo3_4_last;      /* 3、4号舵机最后操作时间 */
        uint32_t servo3_4_interval;  /* 3、4号舵机操作间隔 */
    } player;

    struct {
        uint32_t servo1_last;      /* 舵机1最后操作时间 */
        uint32_t servo1_interval;  /* 当前间隔（毫秒） */
        uint32_t servo2_last;      /* 舵机2最后操作时间 */
        uint32_t servo2_interval;  /* 当前间隔（毫秒） */
        uint32_t eye_last;         /* 眼球最后动作时间 */
        uint32_t eye_interval;     /* 眼球操作间隔 */
        uint32_t servo5_last;      /* 舵机5最后动作时间 */
        uint32_t servo5_interval;  /* 舵机5操作间隔 */
    } silent;
} MotorCtrl;


static MotorCtrl motor_ctrl;                /* 电机控制结构体 */
static QueueHandle_t motor_queue = NULL;    /* 电机队列 */

/* 表情映射表 */
static const struct {
    const char* name;
    void (*action)(void);
} expression_map[] = {{"Happy", servo_Happy_sequence},
                      {"Surprised", servo_surprised_sequence},
                      {"Angry", servo_Embarrassed_sequence},
                      {"Aggrieved", servo_Frustrated_sequence},
                      {"Sleepy", servo_Tired_action},
                      {"Disdain", servo_Disdainful_sequence},
                      {"Cute", servo_Cute_action},
                      {"Quirky", servo_Quirky_action},
                      {"Confident", servo_Confident_action},
                      {"GradualOpenEyes", servo_GradualOpenEyes_action},
                      {"Peek", servo_Peek_action},

                      {"张开嘴巴", servo_open_mouth_action},
                      {"闭上嘴巴", servo_close_mouth_action},
                      {"翻个白眼", servo_flip_eye_action},
                      {"眼睛向上", servo_up_eye_action},
                      {"眼睛向下", servo_down_eye_action},
                      {"眼睛向左", servo_left_eye_action},
                      {"眼睛向右", servo_right_eye_action},
                      {"闭上眼睛", servo_close_eye_action},
                      {"动一下鼻子", servo_move_nose_action},
                      {"动一下眉毛", servo_move_brow_action},
                      {"眨一下眼睛", servo_blink_eye_action},
                      };

/* 私有函数 */
static void process_command(const MotorCommand* cmd);           /* 处理命令 */
static void update_player_mode(void);                           /* 说话状态更新 */
static void update_silent_mode(void);                           /* 静默状态更新 */
static void update_common_servos(void);                         /* 空闲状态更新 */
static void motor_task(void* arg);                              /* 电机任务 */
static const char* motor_state_to_string(MotorState state);     /* 状态名称映射函数 */

static uint16_t get_player_servo3_4_interval(void);             /* 说话状态3、4号舵机间隔 */
static uint16_t get_player_servo2_interval(void);               /* 说话状态2号舵机间隔 */
static uint16_t get_player_servo5_interval(void);               /* 说话状态5号舵机间隔 */
static uint16_t get_silent_servo1_interval(void);               /* 静默状态1号舵机间隔 */
static uint16_t get_silent_servo2_interval(void);               /* 静默状态2号舵机间隔 */
static uint16_t get_silent_eye_interval(void);                  /* 静默状态眼球间隔 */
static uint16_t get_silent_servo5_interval(void);               /* 静默状态5号舵机间隔 */

static uint16_t get_player_servo2_interval(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 
    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 1000;
    } else if(rand_val <= 40) { 
        return 1500; 
    } else if(rand_val <= 60) { 
        return 2000; 
    } else if(rand_val <= 80) { 
        return 2500; 
    } else if(rand_val <= 100) { 
        return 3000; 
    }
    return 1000;
}
static uint16_t get_player_servo3_4_interval(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 
    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 2000;
    } else if(rand_val <= 40) { 
        return 2500; 
    } else if(rand_val <= 60) { 
        return 3000; 
    } else if(rand_val <= 80) { 
        return 3500; 
    } else if(rand_val <= 100) { 
        return 4000; 
    }
    return 2000;
}
static uint16_t get_player_servo5_interval(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 
    // 加权判断（避免浮点运算）
    if(rand_val <= 15) {        
        return 2000;
    } else if(rand_val <= 35) { 
        return 2500; 
    } else if(rand_val <= 50) { 
        return 3000; 
    } else if(rand_val <= 65) { 
        return 4000; 
    } else if(rand_val <= 85) { 
        return 4500; 
    } else if(rand_val <= 100) { 
        return 5000; 
    }
    return 2000;
}
static uint16_t get_silent_servo1_interval(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 
    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 2000;
    } else if(rand_val <= 40) { 
        return 4000; 
    } else if(rand_val <= 60) { 
        return 6000; 
    } else if(rand_val <= 80) { 
        return 8000; 
    } else if(rand_val <= 100) { 
        return 10000; 
    }
    return 2000;
}
static uint16_t get_silent_servo2_interval(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 
    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 4000;
    } else if(rand_val <= 40) { 
        return 6000; 
    } else if(rand_val <= 60) { 
        return 8000; 
    } else if(rand_val <= 80) { 
        return 10000; 
    } else if(rand_val <= 100) { 
        return 12000; 
    }
    return 4000;
}
static uint16_t get_silent_eye_interval(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 
    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 2000;
    } else if(rand_val <= 40) { 
        return 3000; 
    } else if(rand_val <= 60) { 
        return 4000; 
    } else if(rand_val <= 80) { 
        return 5000; 
    } else if(rand_val <= 100) { 
        return 6000; 
    }
    return 2000;
}
static uint16_t get_silent_servo5_interval(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 
    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 2000;
    } else if(rand_val <= 40) { 
        return 2500; 
    } else if(rand_val <= 60) { 
        return 3000; 
    } else if(rand_val <= 80) { 
        return 3500; 
    } else if(rand_val <= 100) { 
        return 4000; 
    }
    return 2000;
}

/* 状态名称映射函数 */
static const char* motor_state_to_string(MotorState state) {
    switch (state) {
        case MOTOR_STATE_IDLE:           return "IDLE";
        case MOTOR_STATE_PLAYER_ING:     return "PLAYER_ING";
        case MOTOR_STATE_SILENT_ING:     return "SILENT_ING";
        case MOTOR_STATE_TURN_ON:        return "TURN_ON";
        case MOTOR_STATE_TURN_OFF:       return "TURN_OFF";
        case MOTOR_STATE_SLEEP_ING:      return "SLEEP_ING";
        case MOTOR_STATE_EXPRESSION:     return "EXPRESSION";
        case MOTOR_STATE_RESET_ALL_MOTOR: return "RESET_ALL_MOTOR";
        case MOTOR_STATE_ERROR:          return "ERROR";
        default:                         return "UNKNOWN";
    }
}

void qmsd_runing_motor_init(void) {
    memset(&motor_ctrl, 0, sizeof(MotorCtrl));
    motor_ctrl.current_state = MOTOR_STATE_IDLE;
    motor_ctrl.previous_state = MOTOR_STATE_IDLE;
    motor_ctrl.state_changed = false;
    motor_ctrl.lock_status = false;
    motor_ctrl.state_finished = false;
    motor_queue = xQueueCreate(MOTOR_QUEUE_SIZE, sizeof(MotorCommand));
    xTaskCreate(motor_task, "motor_ctrl", 4096, NULL, 10, NULL);
    srand(xTaskGetTickCount());
}

static void motor_task(void* arg) {
    MotorCommand cmd = {0};

    while (1) {
        /* 检测状态变化（包括命令触发和状态机自动切换） */
        if(motor_ctrl.previous_state != motor_ctrl.current_state && motor_ctrl.state_changed == false)
        {
            ESP_LOGI(TAG, "motor state: %s -> %s", 
                     motor_state_to_string(motor_ctrl.previous_state),
                     motor_state_to_string(motor_ctrl.current_state));
            motor_ctrl.state_changed = true;  // 标记已处理状态变化
            motor_ctrl.state_finished = false;  // 标记状态未执行
        }

        /* 接收命令,30ms */
        if (xQueueReceive(motor_queue, &cmd, pdMS_TO_TICKS(UPDATE_INTERVAL_MS)) == pdPASS) {
            process_command(&cmd);  //处理命令  一个消息过来，只会执行一次 状态机已在函数内处理
        }

        /* 如果当前状态不是说话状态，则设置第一次进入说话状态 */
        if(motor_ctrl.current_state != MOTOR_STATE_PLAYER_ING) {
            motor_ctrl.player.first_call = true;
        }

        
        /* 根据当前状态执行相应动作 */
        switch (motor_ctrl.current_state) {
            case MOTOR_STATE_PLAYER_ING:    /* 说话中（有声音输出） */
                update_player_mode();
                break;
            case MOTOR_STATE_SILENT_ING:    /* 静默中（无声音输出） */
                update_silent_mode();
                break;
            case MOTOR_STATE_TURN_ON:  /* 开机成功 */
                if(motor_ctrl.state_finished == false) {
                    ESP_LOGI(TAG, "Motor turn on start");
                    motor_ctrl.state_finished = true;
                    servo_turn_on_action();
                    motor_ctrl.state_entry_tick = xTaskGetTickCount();    // 设置状态进入时间
                }
                /* 开机成功1200ms后(此时动作大概执行完成)，状态机自动进入空闲状态 */
                if((xTaskGetTickCount() - motor_ctrl.state_entry_tick) * portTICK_PERIOD_MS >= 1200) {
                    motor_ctrl.previous_state = motor_ctrl.current_state;
                    motor_ctrl.current_state = MOTOR_STATE_IDLE;
                    motor_ctrl.state_changed = false;  // 重置状态变化标志
                    motor_ctrl.state_finished = false;  // 重置状态已执行标志
                    ESP_LOGI(TAG, "Motor turn on success");
                }
                break;
            case MOTOR_STATE_TURN_OFF: /* 关机成功 */
                if(motor_ctrl.state_finished == false) {
                    motor_ctrl.state_finished = true;
                    servo_turn_off_action();
                    motor_ctrl.state_entry_tick = xTaskGetTickCount();    // 设置状态进入时间
                }
                /* 关机成功1200ms后(此时动作大概执行完成)，状态机自动进入空闲状态 */
                if((xTaskGetTickCount() - motor_ctrl.state_entry_tick) * portTICK_PERIOD_MS >= 1200) {
                    motor_ctrl.previous_state = motor_ctrl.current_state;
                    motor_ctrl.current_state = MOTOR_STATE_IDLE;
                    motor_ctrl.state_changed = false;  // 重置状态变化标志
                    motor_ctrl.state_finished = false;  // 重置状态已执行标志
                }
                break;
            case MOTOR_STATE_SLEEP_ING:  /* 睡觉中，连续90秒无声音输出，进入休眠状态，直至唤醒或关机 */
                // ESP_LOGI(TAG, "MOTOR_STATE_SLEEP_ING");
                if(motor_ctrl.state_finished == false) {
                    motor_ctrl.state_finished = true;
                    servo_Sleep2_sequence();
                    motor_ctrl.state_entry_tick = xTaskGetTickCount();    // 设置状态进入时间
                }
                /* 睡觉中1200ms后(此时动作大概执行完成)，状态机自动进入空闲状态 */
                if((xTaskGetTickCount() - motor_ctrl.state_entry_tick) * portTICK_PERIOD_MS >= 1500) {
                    motor_ctrl.previous_state = motor_ctrl.current_state;
                    motor_ctrl.current_state = MOTOR_STATE_IDLE;
                    motor_ctrl.state_changed = false;  // 重置状态变化标志
                    motor_ctrl.state_finished = false;  // 重置状态已执行标志
                }
                break;
            case MOTOR_STATE_RESET_ALL_MOTOR:  /* 复位所有舵机 */
                if(motor_ctrl.state_finished == false) {
                    motor_ctrl.state_finished = true;
                    reset_All_sequence();
                    motor_ctrl.state_entry_tick = xTaskGetTickCount();    // 设置状态进入时间
                }
                /* 复位所有舵机1200ms后(此时动作大概执行完成)，状态机自动进入空闲状态 */
                if((xTaskGetTickCount() - motor_ctrl.state_entry_tick) * portTICK_PERIOD_MS >= 1200) {
                    motor_ctrl.previous_state = motor_ctrl.current_state;
                    motor_ctrl.current_state = MOTOR_STATE_IDLE;
                    motor_ctrl.state_changed = false;  // 重置状态变化标志
                    motor_ctrl.state_finished = false;  // 重置状态已执行标志
                }
                break;

            case MOTOR_STATE_EXPRESSION:  /* 表情变化 */
                if(motor_ctrl.expression.is_start == false)
                {
                    bool is_found = false;
                    /* 遍历表情映射表 */
                    for (size_t i = 0; i < sizeof(expression_map) / sizeof(expression_map[0]); i++) {
                        if (strcmp(cmd.data.expr_name, expression_map[i].name) == 0) {
                            motor_ctrl.expression.index = i;    // 设置表情索引
                            motor_ctrl.expression.duration = cmd.data.duration_ms;    // 设置表情持续时间
                            expression_map[i].action();
                            is_found = true;
                            break;
                        }
                    }
                    if (!is_found) {    // 如果表情不存在，设置错误状态
                        ESP_LOGE(TAG, "Expression not found: %s", cmd.data.expr_name);
                        motor_ctrl.current_state = MOTOR_STATE_ERROR;
                    }
                    motor_ctrl.expression.is_start = true;    /* 设置表情开始执行 */
                    motor_ctrl.state_finished = true;  // 标记状态已执行
                    motor_ctrl.state_entry_tick = xTaskGetTickCount();    // 设置状态进入时间
                }
                /* 表情持续时间到后，复位舵机 */
                if ((xTaskGetTickCount() - motor_ctrl.state_entry_tick) * portTICK_PERIOD_MS >= motor_ctrl.expression.duration) {
                    extern uint16_t expression_transition_time;
                    reset_All_sequence_for_transition_time(expression_transition_time);    // 还原所有舵机
                    motor_ctrl.state_finished = false;  // 重置状态已执行标志
                    // 表情结束，状态由外部逻辑控制
                    motor_ctrl.previous_state = motor_ctrl.current_state;
                    motor_ctrl.current_state = MOTOR_STATE_IDLE;
                    motor_ctrl.state_changed = false;  // 重置状态变化标志
                    motor_ctrl.expression.is_start = false;    /* 设置表情未开始执行 */
                }
                break;
            
            case MOTOR_STATE_ERROR:  /* 错误状态处理 */
                ESP_LOGE(TAG, "Motor in error state, attempting recovery");
                // 复位所有舵机
                reset_All_sequence();
                // 恢复到空闲状态
                motor_ctrl.previous_state = motor_ctrl.current_state;
                motor_ctrl.current_state = MOTOR_STATE_IDLE;
                motor_ctrl.state_changed = false;  // 重置状态变化标志
                break;
            
            default:
                break;
        }

        /* 空闲状态动作 */
        update_common_servos();

        /* 根据当前状态，延迟150ms或100ms;说话状态延迟150ms，其他状态延迟100ms */
        if (motor_ctrl.current_state == MOTOR_STATE_PLAYER_ING) {
            vTaskDelay(pdMS_TO_TICKS(140));
        } else {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

static void process_command(const MotorCommand* cmd) 
{
    motor_ctrl.previous_state = motor_ctrl.current_state;  //记录上一次状态
    motor_ctrl.state_changed = false;  // 重置状态变化标志
    motor_ctrl.state_finished = false;  // 标记状态未执行

    /* 处理命令, CMD_SET_STATE, CMD_SET_EXPRESSION, CMD_RESET_ALL */
    switch (cmd->type) {
        case CMD_SET_STATE:                                        /* 设置舵机状态 */
            motor_ctrl.current_state = cmd->data.state;            //更新当前状态
            break;

        case CMD_SET_EXPRESSION:  /* 设置表情 */
            motor_ctrl.current_state = MOTOR_STATE_EXPRESSION;    // 设置状态为表情状态
            motor_ctrl.expression.is_start = false;    /* 设置表情未开始执行 */
            break;

        case CMD_RESET_ALL:  /* 复位所有舵机 */
            motor_ctrl.current_state = MOTOR_STATE_RESET_ALL_MOTOR;
            break;

        default:
            break;
    }
    ESP_LOGW(TAG, "set motor state: %s", motor_state_to_string(motor_ctrl.current_state));
}





// 说话状态
static void update_player_mode(void) 
{
    uint32_t now = xTaskGetTickCount();

    /* 1号舵机控制 */
    if (motor_ctrl.player.first_call) {
        servo1_sound_active_mode(true);
        servo1_sound_active_mode(false);
        motor_ctrl.player.first_call = false;
    } else {
        servo1_sound_active_mode(false);
    }

    /*--------- 3/4号舵机眼球控制 ---------*/
    if ((now - motor_ctrl.player.servo3_4_last) * portTICK_PERIOD_MS >= motor_ctrl.player.servo3_4_interval) 
    {
        extern uint16_t doa_angle_flag;
        if(doa_angle_flag != 1)
        {
            execute_L_R_eye_action();
        }else{
            doa_angle_flag = 0;
        }
        motor_ctrl.player.servo3_4_last = now;
        motor_ctrl.player.servo3_4_interval = get_player_servo3_4_interval();
    }

    /* 2号舵机随机间隔 */
    if ((now - motor_ctrl.player.servo2_last) * portTICK_PERIOD_MS >= motor_ctrl.player.servo2_interval) {
        servo2_speech_action();
        motor_ctrl.player.servo2_last = now;
        motor_ctrl.player.servo2_interval = get_player_servo2_interval();
    }

    /* 5号舵机随机间隔 */
    if ((now - motor_ctrl.player.servo5_last) * portTICK_PERIOD_MS >= motor_ctrl.player.servo5_interval) {
        servo5_action();
        motor_ctrl.player.servo5_last = now;
        motor_ctrl.player.servo5_interval = get_player_servo5_interval();
    }
}


/* 静默模式更新函数 */
static void update_silent_mode(void) 
{
    const uint32_t now = xTaskGetTickCount();
    const uint32_t current_ms = now * portTICK_PERIOD_MS;


    /*--------- 1号舵机三步循环 ---------*/
    if (current_ms - motor_ctrl.silent.servo1_last >= motor_ctrl.silent.servo1_interval) {
        servo1_silent_mode(true);
        // servo1_silent_mode(false);
        // servo1_silent_mode(false);

        // 更新计时器和间隔（2-4秒随机）
        motor_ctrl.silent.servo1_last = current_ms;
        motor_ctrl.silent.servo1_interval = get_silent_servo1_interval();
    }

    /*--------- 2号舵机三步循环 ---------*/
    if (current_ms - motor_ctrl.silent.servo2_last >= motor_ctrl.silent.servo2_interval) 
    {
        servo2_silent_action();
        // 更新计时器和间隔（4-8秒随机）
        motor_ctrl.silent.servo2_last = current_ms;
        motor_ctrl.silent.servo2_interval = get_silent_servo2_interval();
    }

    /*--------- 3/4号舵机眼球控制 ---------*/
    if (current_ms - motor_ctrl.silent.eye_last >= motor_ctrl.silent.eye_interval) {
        extern uint16_t doa_angle_flag;
        if(doa_angle_flag != 1)
        {
            execute_random_eye_action();
        }else{
            doa_angle_flag = 0;
        }
        motor_ctrl.silent.eye_last = current_ms;
        motor_ctrl.silent.eye_interval = get_silent_eye_interval();
    }

    /*--------- 5号舵机常规动作 ---------*/
    if (current_ms - motor_ctrl.silent.servo5_last >= motor_ctrl.silent.servo5_interval) {
        servo5_action();
        motor_ctrl.silent.servo5_last = current_ms;
        motor_ctrl.silent.servo5_interval = get_silent_servo5_interval();
    }
}

static void update_common_servos(void) {
    /* 空闲状态动作 */
    if (motor_ctrl.current_state == MOTOR_STATE_IDLE) 
    {
        static uint32_t last_action = 0;
        uint32_t now = xTaskGetTickCount();
        if ((now - last_action) * portTICK_PERIOD_MS >= 2000 + (rand() % 2000)) {
            // servo5_action();
            last_action = now;
        }
    }
}



/* 公有接口实现 */
void qmsd_motor_set_state(MotorState new_state) {
    if(motor_ctrl.lock_status == true && new_state != MOTOR_STATE_TURN_OFF) {
        return;
    }
    MotorCommand cmd = {.type = CMD_SET_STATE, .data.state = new_state};
    if(xQueueSend(motor_queue, &cmd, portMAX_DELAY) != pdPASS)
    {
        ESP_LOGE(TAG, "motor_queue send failed: %d, %s", __LINE__, __func__);
    }
}

MotorState qmsd_motor_get_state(void) {
    return motor_ctrl.current_state;
}

/* 设置表情(1000-3000ms随机) */
void qmsd_motor_set_expression(const char* expr_name, uint32_t duration_ms) {
    if(motor_ctrl.lock_status == true) {
        return;
    }
    MotorCommand cmd = {0};
    cmd.type = CMD_SET_EXPRESSION;
    if(duration_ms == 0) {
        duration_ms = 1000 + (rand() % 2000);
    }else{

    }
    
    cmd.data.duration_ms = duration_ms;

    ESP_LOGI(TAG, "set expression: %s, duration: %"PRId32, expr_name, cmd.data.duration_ms);
    memcpy(cmd.data.expr_name, expr_name, sizeof(cmd.data.expr_name));

    if(xQueueSend(motor_queue, &cmd, portMAX_DELAY) != pdPASS)
    {
        ESP_LOGE(TAG, "motor_queue send failed: %d, %s", __LINE__, __func__);
    }
}

void qmsd_motor_reset_all(void) {
    if(motor_ctrl.lock_status == true) {
        return;
    }
    MotorCommand cmd = {.type = CMD_RESET_ALL};
    if(xQueueSend(motor_queue, &cmd, portMAX_DELAY) != pdPASS)
    {
        ESP_LOGE(TAG, "motor_queue send failed: %d, %s", __LINE__, __func__);
    }
}

void qmsd_motor_set_status_auto(MotorCmdType type, MotorState new_state, const char* expr_name) {
    if(motor_ctrl.lock_status == true) {
        return;
    }
    switch (type) {
        case CMD_SET_STATE: {
            qmsd_motor_set_state(new_state);
            break;
        }
        case CMD_RESET_ALL: {
            qmsd_motor_reset_all();
            break;
        }
        case CMD_SET_EXPRESSION: {
            qmsd_motor_set_expression(expr_name, 0);
        }

        default:
            break;
    }
}

void qmsd_motor_lock(void) {
    motor_ctrl.lock_status = true;
}

void qmsd_motor_unlock(void) {
    motor_ctrl.lock_status = false;
}

bool qmsd_motor_get_lock_status(void) {
    return motor_ctrl.lock_status;
}

