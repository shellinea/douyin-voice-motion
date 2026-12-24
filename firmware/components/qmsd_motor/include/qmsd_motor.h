#ifndef __QMSD_MOTOR_H__
#define __QMSD_MOTOR_H__
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/ledc.h"
#include "doa_focus.h"
#include "freertos/semphr.h"

// LEDC 配置参数
#define LEDC_TIMER          LEDC_TIMER_0
#define LEDC_MODE           LEDC_LOW_SPEED_MODE
#define LEDC_CHANNEL        LEDC_CHANNEL_0
//0~8191 对应 13 位分辨率 -->  1<<13
#define LEDC_DUTY_RES       LEDC_TIMER_13_BIT

#define LEDC_FREQUENCY      (50)     // 50HZ
#define LEDC_GPIO_PWM1       (13)     // 作为 PWM 输出
#define LEDC_GPIO_PWM2       (14)     // 作为 PWM 输出
#define LEDC_GPIO_PWM3       (15)     // 作为 PWM 输出
#define LEDC_GPIO_PWM4       (16)     // 作为 PWM 输出
#define LEDC_GPIO_PWM5       (17)     // 作为 PWM 输出
#define LEDC_PWM_NUMS        (5)     //

#define MIN_PULSE_US        (500)     // 最小脉冲宽度
#define MAX_PULSE_US        (2500)     // 最大脉冲宽度


// 动作步骤定义
typedef struct {
    volatile uint16_t target_pulse;     // 目标脉冲（μs）
    volatile uint16_t transition_time;  // 过渡时间（ms）
    volatile uint16_t hold_time;        // 保持时间（ms）
    const char* name;
} Step_t;

// 舵机动作序列
typedef struct {
    uint8_t servo_num;         // 舵机编号（1~5）
    eye_origin_t eye_origin;
    Step_t steps[10];           // 最大10个步骤
    uint8_t step_count;        // 实际步骤数
    bool reverse_loop;         // 是否反向循环
    uint8_t loop_times;        // 循环次数（0=无限）
    uint8_t current_step;      // 当前步骤索引
    int8_t direction;          // 方向（1正向/-1反向）

    uint32_t step_start_tick;   // 新增：记录步骤开始时间
    bool is_transitioning;      // 新增：是否正在过渡中
    uint8_t cycle_counter;
    bool listen_blink;          // 5 号倾听眨眼整组保护，序列结束时一并清零
} ServoSequence_t;

//舵机状态结构体
typedef struct {
    ServoSequence_t sequence;      
    
    volatile bool is_busy;          //舵机忙碌标志  true(忙碌)  false(空闲)
    volatile bool need_clear;       //需要清理（停止）标志位 true（需要停止）
    volatile bool just_stopped;    //刚刚停止标志 true（刚刚调用过ledc_fade_stop）
    volatile bool fade_active;     //fade激活标志 true（fade正在进行）
} Servo_status_t;

typedef enum
{
    SERVO_TYPE_CTL  = 0,     //舵机控制
    SERVO_TYPE_STOP = 1,     //
    SERVO_TYPE_RESET = 2,     //

    SERVO_TYPE_MAX     //
}Servo_type_t;

typedef struct {
    Servo_type_t servo_type;

    ServoSequence_t sequence;      
} Servo_ctl_t;


void qmsd_motor_init(void);
//pwm 通道初始化
void init_ledc_channels(void);


/**
 * @brief 设置 LEDC 淡入淡出功能，限时。
 * 
 * @param speed_mode 选择具有指定速度模式的 LEDC 通道组。请注意，并非所有目标都支持 High Speed 模式。
 * @param 通道 LEDC 通道索引 （0 - LEDC_CHANNEL_MAX-1），从 ledc_channel_t 中选择
 * @param pulseWidth 脉冲宽度（us）
 * @param max_fade_time_ms 淡化的最长时间 （ ms ）。
 * @param fade_mode 是否阻止直到淡化完成。LEDC_FADE_NO_WAIT(不阻塞等待) LEDC_FADE_WAIT_DONE（阻塞等待）
 *
 * @return
 * - ESP_OK 成功
 * - ESP_ERR_INVALID_ARG 参数错误
 * - ESP_ERR_INVALID_STATE 通道未初始化
 * - ESP_FAIL 函数初始化错误
 * 
 */
esp_err_t user_set_fade_with_time(ledc_mode_t speed_mode, ledc_channel_t channel, 
                                    uint32_t pulseWidth, int max_fade_time_ms,
                                    ledc_fade_mode_t fade_mode);


/**
 * @brief 启动舵机动作序列（线程安全版本）
 * 
 * @param servo_num 舵机编号（1~5）
 * @param steps 步骤数组指针
 * @param step_count 实际步骤数（1~10）
 * @param start_step 起始步骤索引（0 ~ step_count-1）
 * @param reverse 是否反向循环
 * @param loops 循环次数（0=无限循环）
 * @return esp_err_t 
 *   - ESP_OK 成功
 *   - ESP_ERR_INVALID_ARG 参数错误
 */
esp_err_t start_servo_sequence(uint8_t servo_num, const Step_t* steps, uint8_t step_count,
    uint8_t start_step, bool reverse, uint8_t loops);

// Ambient eye sequences have two steps. ServoCtrl handles DOA directly.
esp_err_t start_brow_ambient(const Step_t steps[2]);
esp_err_t start_corner_ambient(const Step_t steps[2]);
esp_err_t start_eye_sequence(uint8_t servo_num, const Step_t *steps, eye_origin_t origin);


/* 停止舵机动作序列 */
esp_err_t stop_servo_sequence(uint8_t servo_num);

/* 复位某个舵机 1~5 */
esp_err_t reset_servo_sequence(uint8_t servo_num);

/* 开机动作 */
void servo_turn_on_action(void);
/* 关机动作 */
void servo_turn_off_action(void);


/* 开心 大笑 */
void servo_Happy_sequence(void);


/* 惊讶/惊叹 速率正常级 */
void servo_surprised_sequence(void);

/* 为难/困惑/生气 */
void servo_Embarrassed_sequence(void);



/* 沮丧/委屈 速率 */
void servo_Frustrated_sequence(void);

/* 劳累/犯困 速率  缓慢推进再还原 */
void servo_Tired_action(void);

/* 鄙视 */
void servo_Disdainful_sequence(void);

/* 卖萌 速率正常级 */
void servo_Cute_action(void);

/* 古灵精怪 速率正常级 */
void servo_Quirky_action(void);


/* 1号舵机 有声音输出时 */
void servo1_sound_active_mode(bool first_flag);
/* 2号舵机 有声音输出时的完整动作 */
void servo2_speech_action(void);
/* 2号舵机 无声音输出时 */
void servo2_silent_action(void);
/* 1号舵机 无声音输出时 */
void servo1_silent_mode(bool first_flag) ;


/* 4号舵机共同控制眼球转动，向上 */
void servo_U_D_up_action(void);

/* 4号舵机共同控制眼球转动，向下 */
void servo_U_D_down_action(void);

/* 3号舵机共同控制眼球转动，向左 */
void servo_L_R_left_action(void);

/* 3号舵机共同控制眼球转动，向右 */
void servo_L_R_right_action(void);


/* 3/4号舵机共同控制眼球转动，向左 */
void servo_3_4_left_action(void);

/* 3/4号舵机共同控制眼球转动，向右 */
void servo_3_4_right_action(void);

/* 3/4号舵机共同控制眼球转动， 左上 */
void servo_3_4_left_up_action(void);

/* 3/4号舵机共同控制眼球转动， 左下 */
void servo_3_4_left_down_action(void);

/* 3/4号舵机共同控制眼球转动， 右上 */
void servo_3_4_right_up_action(void);

/* 3/4号舵机共同控制眼球转动， 右下 */
void servo_3_4_right_down_action(void);

/* 有无声音播放都要运行 */
void servo5_action(void);

/* 睡眠状态 */
void servo_sleep_action(void);



/* 眼球随机转动 */
void execute_random_eye_action(void);

/* 可以睡觉了 唤醒后还原 */
void servo_Sleep2_sequence(void);

/* 复位所有舵机 */
void reset_All_sequence(void);

/* 复位所有舵机 过渡时间 */
void reset_All_sequence_for_transition_time(uint16_t transition_time);

/* 眼球左右转动 */
void execute_L_R_eye_action(void);

/* 自信 坚定 认可 */
void servo_Confident_action(void);

/* 停止所有舵机动作 */
void stop_All_sequence(void);

/* 复位指定舵机 过渡时间 */
void reset_sequence_for_transition_time(uint16_t transition_time, uint8_t servo_num);




/* 2号舵机 有声音输出时的完整动作 tmp */
void servo2_speech_action_for_tmp(void);
/* 5号舵机 有声音输出时的完整动作 tmp */
void servo5_action_for_tmp(void);

/* 张开嘴巴 */
void servo_open_mouth_action(void);
/* 闭上嘴巴 */
void servo_close_mouth_action(void);
/* 翻个白眼 */
void servo_flip_eye_action(void);
/* 眼睛向上 */
void servo_up_eye_action(void);
/* 眼睛向下 */
void servo_down_eye_action(void);
/* 眼睛向左 */
void servo_left_eye_action(void);
/* 眼睛向右 */
void servo_right_eye_action(void);
/* 闭上眼睛 */
void servo_close_eye_action(void);
/* 动一下鼻子 */
void servo_move_nose_action(void);
/* 动一下眉毛 */
void servo_move_brow_action(void);
/* 慢慢睁眼表情 */
void servo_GradualOpenEyes_action(void);
/* 偷看表情 */
void servo_Peek_action(void);
/* 眨一下眼睛 */
void servo_blink_eye_action(void);

#if 0
/* 抿嘴微笑 2 */
void servo_Smirk2_sequence(void);

/* 张嘴微笑 2 速率正常级 */
void servo_BroadSmile2_sequence(void);

/* 为难/困惑/生气 2 速率正常级 */
void servo_Embarrassed2_sequence(void);
#endif

#endif //__QMSD_MOTOR_H__
