#include "qmsd_motor.h"
#include "mouth_rhythm.h"
#include "stdbool.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>


//随机速率 3/4号舵机
static uint16_t get_speech_for_servo3_4(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 200;
    } else if(rand_val <= 40) { 
        return 350; 
    } else if(rand_val <= 60) { 
        return 500; 
    } else if(rand_val <= 80) { 
        return 650; 
    } else if(rand_val <= 100) { 
        return 800; 
    }
    return 200; 
}
static uint16_t get_hold_time_for_servo3_4(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 200;
    } else if(rand_val <= 40) { 
        return 300; 
    } else if(rand_val <= 60) { 
        return 400; 
    } else if(rand_val <= 80) { 
        return 500; 
    } else if(rand_val <= 100) { 
        return 600; 
    }
    return 200; 
}


// 全局定义（避免重复计算）
static const uint16_t SOUND_POSITIONS[] = {600, 700, 800, 900, 1000, 1070};
enum { POS_COUNT = sizeof(SOUND_POSITIONS)/sizeof(*SOUND_POSITIONS) };

/* V3: use the validated speech travel in both builds; keep V2 timing. */
uint16_t mouth_rhythm_pulse(mr_pose_t pose)
{
    static const uint16_t closed[] = {500, 550, 600};
    static const uint16_t open[] = {900, 1000, 1100, 1200, 1300};
    if (pose == MR_OPEN) return open[rand() % (sizeof open / sizeof open[0])];
    if (pose == MR_CLOSED) return closed[rand() % (sizeof closed / sizeof closed[0])];
    if (pose == MR_RELAX) return SOUND_POSITIONS[1 + rand() % 2];
    return SOUND_POSITIONS[0];
}

/**
 * @brief 获取声音模式加权随机脉冲值（基于 SOUND_POSITIONS）
 */
static uint16_t get_weighted_sound_pulse(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val < 10) {        // 0-9 → 10%
        return SOUND_POSITIONS[0]; // 600
    } else if(rand_val < 20) { // 10-19 → 10%
        return SOUND_POSITIONS[1]; // 700
    } else if(rand_val < 30) { // 20-29 → 10%
        return SOUND_POSITIONS[2]; // 800
    } else if(rand_val < 40) { // 30-39 → 10%
        return SOUND_POSITIONS[3]; // 900
    } else if(rand_val < 60) { // 40-59 → 20%
        return SOUND_POSITIONS[4]; // 1000
    } else if(rand_val < 75) { // 60-74 → 15%
        return SOUND_POSITIONS[5]; // 1070
    } else { // 75-99 → 25%
        return SOUND_POSITIONS[4]; // 1000
    }
    return SOUND_POSITIONS[0];
}

// 全局状态容器
typedef struct {
    uint16_t positions[POS_COUNT];
    uint8_t current_pos;
    bool initialized;
} SequenceState;

static SequenceState seq_state = {
    .initialized = false
};

// 洗牌算法
static void shuffle_sequence(uint8_t exclude_idx) 
{
    // 初始化完整候选池
    uint8_t pool[POS_COUNT];
    uint8_t valid_count = 0;
    
    for (uint8_t i=0; i<POS_COUNT; i++) 
    {
        if (i != exclude_idx) 
        {
            pool[valid_count++] = i;
        }
    }

    // Knuth-Durstenfeld Shuffle算法
    for (uint8_t i=valid_count-1; i>0; i--) 
    {
        uint8_t j = rand() % (i+1);
        uint8_t temp = pool[i];
        pool[i] = pool[j];
        pool[j] = temp;
    }

    // 转换为实际脉冲值
    for (uint8_t i=0; i<valid_count; i++) 
    {
        seq_state.positions[i] = SOUND_POSITIONS[pool[i]];
    }
    seq_state.current_pos = 0;
}

// 1号舵机 有声音输出时
void servo1_sound_active_mode(bool first_flag) 
{
/*
首次调用时 servo_sound_active_mode(true); --> 先从1100 -> 1300
后续循环调用 servo_sound_active_mode(false); --> 900 <-> 1100(%) <-> 1300 <-> 1500 <-> 1700  五个点位随机切换
*/
    if (first_flag || !seq_state.initialized) 
    {
        // 初始化从1100到1200(索引3)
        Step_t init_step = {1200, 180, 0, "Init"};
        start_servo_sequence(1, &init_step, 1, 0, false, 1);
        
        // 生成首个排除1200的序列
        shuffle_sequence(3); 
        seq_state.initialized = true;
        return;
    }

    if (seq_state.current_pos >= POS_COUNT-1) // 保留最后一个位置用于衔接
    {
        // 获取当前末尾位置索引
        uint16_t last_pulse = seq_state.positions[POS_COUNT-2];
        uint8_t last_idx = 0;
        while(SOUND_POSITIONS[last_idx] != last_pulse) last_idx++;
        
        // 生成排除该位置的新序列
        shuffle_sequence(last_idx);
    }

    // 发送当前步骤并递进
    Step_t step = 
    {
        .target_pulse = seq_state.positions[seq_state.current_pos],
        .transition_time = 165, // 添加±20ms随机扰动
        .hold_time = (seq_state.current_pos == POS_COUNT-2) ? 50 : 0,
        .name = "Dynamic"
    };
    
    start_servo_sequence(1, &step, 1, 0, false, 1);
    seq_state.current_pos++;

}

// 静默模式目标位置数组
static const uint16_t SILENT_POSITIONS[] = {500, 550, 600, 650, 700};
enum { 
    SILENT_POS_COUNT = sizeof(SILENT_POSITIONS)/sizeof(*SILENT_POSITIONS),
    MIN_SILENT_POS = 500,
    MAX_SILENT_POS = 700
};
static uint16_t get_next_silent_position(void) 
{
    static int8_t current_idx = -1;
    
    // 参数检查
    if(SILENT_POS_COUNT < 2) 
    {
        return SILENT_POSITIONS[0]; // 返回默认值
    }

    // 生成候选池
    uint8_t available[SILENT_POS_COUNT-1];
    uint8_t valid_count = 0;
    
    for(uint8_t i=0; i<SILENT_POS_COUNT; i++) 
    {
        if(current_idx == -1 || i != current_idx) 
        {
            available[valid_count++] = i;
        }
    }

    // 随机选择新位置
    uint8_t new_idx = available[rand() % valid_count];
    current_idx = new_idx;
    
    // 边界保护
    uint16_t pulse = SILENT_POSITIONS[new_idx];
    return (pulse >= MIN_SILENT_POS && pulse <= MAX_SILENT_POS) ? 
           pulse : SILENT_POSITIONS[0];
}
uint16_t get_silent_servo1_interval(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 
    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 200;
    } else if(rand_val <= 40) { 
        return 300; 
    } else if(rand_val <= 60) { 
        return 400; 
    } else if(rand_val <= 80) { 
        return 500; 
    } else if(rand_val <= 100) { 
        return 600; 
    }
    return 200;
}
// 1号舵机 无声音输出时
void servo1_silent_mode(bool first_flag) 
{
#if 0
    if (first_flag) 
    {
        // 初始化从1100(索引1)到1300(索引2)
        Step_t init_step = {800, 200, 0, "Init"};
        start_servo_sequence(1, &init_step, 1, 0, false, 1);
        return;
    }

    uint16_t target_pulse = get_next_silent_position();
    // 添加参数校验
    if(target_pulse < MIN_SILENT_POS || target_pulse > MAX_SILENT_POS) 
    {
        target_pulse = (MIN_SILENT_POS + MAX_SILENT_POS)/2; // 回中保护
    }
    Step_t steps_servo1[] = {
        {target_pulse, 180, 0, "SilentStep"}};
    start_servo_sequence(1, steps_servo1, 1, 0, false, 1);


    // 回到
    Step_t last_step = {800, 200, 0, "Last"};
    start_servo_sequence(1, &last_step, 1, 0, false, 1);
#endif
    uint16_t target_pulse = get_next_silent_position();
    uint16_t target_pulse2 = get_next_silent_position();
    uint16_t target_pulse3 = get_next_silent_position();
    // 添加参数校验
    if(target_pulse < MIN_SILENT_POS || target_pulse > MAX_SILENT_POS) 
    {
        target_pulse = (MIN_SILENT_POS + MAX_SILENT_POS)/2; // 回中保护
    }
    target_pulse2 = get_next_silent_position();
    // 添加参数校验
    if(target_pulse2 < MIN_SILENT_POS || target_pulse2 > MAX_SILENT_POS) 
    {
        target_pulse2 = (MIN_SILENT_POS + MAX_SILENT_POS)/2; // 回中保护
    }
    target_pulse3 = get_next_silent_position();
    // 添加参数校验
    if(target_pulse3 < MIN_SILENT_POS || target_pulse3 > MAX_SILENT_POS) 
    {
        target_pulse3 = (MIN_SILENT_POS + MAX_SILENT_POS)/2; // 回中保护
    }
    /* 1号舵机：行程速率 */
    uint16_t transition_time = get_silent_servo1_interval();
    Step_t steps_servo1[] = {
        {700, transition_time, 0, "SilentStep"},
        {target_pulse, transition_time, 0, "SilentStep"},
        {target_pulse2, transition_time, 0, "SilentStep"},
        {target_pulse3, transition_time, 0, "SilentStep"},
        {700, transition_time, 0, "SilentStep"},
    };
    start_servo_sequence(1, steps_servo1, 5, 0, false, 1);
    return;
}

/**
 * @brief 获取语音模式加权随机脉冲值
 */
static uint16_t get_speech_pulse(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
      // 加权判断（避免浮点运算）
    if(rand_val < 19) {        // 20%
        return 1200;
    } else if(rand_val < 39) { // 20%
        return 1300;  
    } else if(rand_val < 59) { // 20%
        return 1400; 
    } else if(rand_val < 79) { // 20%
        return 1500; 
    } else if(rand_val < 99) { // 20%
        return 1600; 
    }
    return 1200;
}
static uint16_t get_speech_pulse2(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val <= 50) { 
        return 850;
    } else if(rand_val <= 75) { 
        return 900;
    } else if(rand_val <= 100) { 
        return 950;
    }
    return 850;
}
static uint16_t get_speech_transition_time(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 300;
    } else if(rand_val <= 40) { 
        return 450; 
    } else if(rand_val <= 60) { 
        return 600; 
    } else if(rand_val <= 80) { 
        return 750; 
    } else if(rand_val <= 100) { 
        return 900; 
    }
    return 300;
}
static uint16_t get_speech_hold_time(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 
    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 200;
    } else if(rand_val <= 40) { 
        return 300; 
    } else if(rand_val <= 60) { 
        return 400; 
    } else if(rand_val <= 80) { 
        return 500; 
    } else if(rand_val <= 100) { 
        return 600; 
    }
    return 200;
}
// 2号舵机 有声音输出时的完整动作
void servo2_speech_action(void)
{
    // 生成0-99的随机数（100个可能值）
    uint8_t rand_val = rand() % 100;
    uint16_t transition_time_target = get_speech_transition_time();
    uint16_t transition_time_reset = get_speech_transition_time();
    uint16_t hold_time = get_speech_hold_time();

    uint16_t target_pulse = 0;
    //  随机两个方向
    if(rand_val < 90) {        // 90% get_speech_pulse
        target_pulse = get_speech_pulse();
    } 
    else if(rand_val < 100) {   // 10% get_speech_pulse2
        target_pulse = get_speech_pulse2();
    } 
    // 2号舵机
    Step_t steps_servo2[] = {
        {1100, transition_time_reset, 50, "ResetPos"},
        {target_pulse, transition_time_target, hold_time, "TargetMove"},
    };
    // 启动连续动作序列（执行完自动停止）
    start_servo_sequence(2, steps_servo2, 2, 0, true, 1);
}

// 2号舵机 无声音输出时
void servo2_silent_action(void)
{
    uint16_t transition_time_target = get_speech_transition_time();
    uint16_t transition_time_reset = get_speech_transition_time();
    uint16_t target_pulse = get_speech_pulse2();
    // 2号舵机
    Step_t steps_servo2[] = {
        {1100, transition_time_reset, 50, "ResetPos"},
        {target_pulse, transition_time_target, 0, "TargetMove"},
    };
    start_servo_sequence(2, steps_servo2, 2, 0, true, 1);
}

// 随机脉冲值，眼球上转动
static uint16_t get_speech_for_U_D_servo3_4_U(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {
        return 1700;
    } else if(rand_val <= 40) { 
        return 1750;
    } else if(rand_val <= 60) { 
        return 1800;
    } else if(rand_val <= 80) { 
        return 1850;
    } else if(rand_val <= 100) { 
        return 1900; 
    } 
    return 1700; 
}
// 随机脉冲值，眼球右转动
static uint16_t get_speech_for_U_D_servo3_4_D(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 1100;
    } else if(rand_val <= 40) { 
        return 1150; 
    } else if(rand_val <= 60) { 
        return 1200; 
    } else if(rand_val <= 80) { 
        return 1250; 
    } else if(rand_val <= 100) { 
        return 1300; 
    } 
    return 1100; 
}
// 随机脉冲值，眼球左转动
static uint16_t get_speech_for_L_R_servo3_4_L(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 900;
    } else if(rand_val <= 40) { 
        return 1000; 
    } else if(rand_val <= 60) { 
        return 1100; 
    } else if(rand_val <= 80) { 
        return 1200; 
    } else if(rand_val <= 100) { 
        return 1300; 
    } 
    return 900; 
}
// 随机脉冲值，眼球右转动
static uint16_t get_speech_for_L_R_servo3_4_R(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 1700;
    } else if(rand_val <= 40) { 
        return 1800; 
    } else if(rand_val <= 60) { 
        return 1900; 
    } else if(rand_val <= 80) { 
        return 2000; 
    } else if(rand_val <= 100) { 
        return 2100; 
    } 
    return 1700; 
}
// 3/4号舵机共同控制眼球转动，向左
void servo_L_R_left_action(void)
{
    uint16_t transition_time_target = get_speech_for_servo3_4();
    uint16_t transition_time_reset = get_speech_for_servo3_4();
    uint16_t target_pulse = get_speech_for_L_R_servo3_4_L();
    uint16_t hold_time = get_hold_time_for_servo3_4();
    Step_t servo3_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO3"},
        {target_pulse, transition_time_target, hold_time, "UP_SERVO3"}, 
    };
    start_servo_sequence(3, servo3_step, 2, 1, true, 1);

    Step_t servo4_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO4"},
        {1500, transition_time_target, hold_time, "UP_SERVO4"}, 
    };
    start_servo_sequence(4, servo4_step, 2, 1, true, 1);
}

// 3/4号舵机共同控制眼球转动，向右
void servo_L_R_right_action(void)
{
    uint16_t transition_time_target = get_speech_for_servo3_4();
    uint16_t transition_time_reset = get_speech_for_servo3_4();
    uint16_t target_pulse = get_speech_for_L_R_servo3_4_R();
    uint16_t hold_time = get_hold_time_for_servo3_4();
    Step_t servo3_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO3"},
        {target_pulse, transition_time_target, hold_time, "UP_SERVO3"}, 
    };
    start_servo_sequence(3, servo3_step, 2, 1, true, 1);

    Step_t servo4_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO4"},
        {1500, transition_time_target, hold_time, "UP_SERVO4"}, 
    };
    start_servo_sequence(4, servo4_step, 2, 1, true, 1);
}

// 3/4号舵机共同控制眼球转动，向上
void servo_U_D_up_action(void)
{
    uint16_t transition_time_target = get_speech_for_servo3_4();
    uint16_t transition_time_reset = get_speech_for_servo3_4();
    uint16_t target_pulse = get_speech_for_U_D_servo3_4_U();
    uint16_t hold_time = get_hold_time_for_servo3_4();
    Step_t servo3_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO3"},
        {1500, transition_time_target, hold_time, "UP_SERVO3"}, 
    };
    start_servo_sequence(3, servo3_step, 2, 1, true, 1);

    Step_t servo4_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO4"},
        {target_pulse, transition_time_target, hold_time, "UP_SERVO4"}, 
    };
    start_servo_sequence(4, servo4_step, 2, 1, true, 1);
}

// 3/4号舵机共同控制眼球转动，向下
void servo_U_D_down_action(void)
{
    uint16_t transition_time_target = get_speech_for_servo3_4();
    uint16_t transition_time_reset = get_speech_for_servo3_4();
    uint16_t target_pulse = get_speech_for_U_D_servo3_4_D();
    uint16_t hold_time = get_hold_time_for_servo3_4();
    Step_t servo3_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO3"},
        {1500, transition_time_target, hold_time, "UP_SERVO3"}, 
    };
    start_servo_sequence(3, servo3_step, 2, 1, true, 1);

    Step_t servo4_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO4"},
        {target_pulse, transition_time_target, hold_time, "UP_SERVO4"}, 
    };
    start_servo_sequence(4, servo4_step, 2, 1, true, 1);
}

// 3/4号舵机共同控制眼球转动， 左上
void servo_3_4_left_up_action(void)
{
    uint16_t transition_time_target = get_speech_for_servo3_4();
    uint16_t transition_time_reset = get_speech_for_servo3_4();
    uint16_t target_pulse = get_speech_for_U_D_servo3_4_U();
    uint16_t target_pulse2 = get_speech_for_L_R_servo3_4_L();
    uint16_t hold_time = get_hold_time_for_servo3_4();
    Step_t servo3_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO3"},
        {target_pulse2, transition_time_target, hold_time, "UP_SERVO3"}, 
    };
    start_servo_sequence(3, servo3_step, 2, 1, true, 1);

    Step_t servo4_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO4"},
        {target_pulse, transition_time_target, hold_time, "UP_SERVO4"}, 
    };
    start_servo_sequence(4, servo4_step, 2, 1, true, 1);
}

// 3/4号舵机共同控制眼球转动， 左下
void servo_3_4_left_down_action(void)
{
    uint16_t transition_time_target = get_speech_for_servo3_4();
    uint16_t transition_time_reset = get_speech_for_servo3_4();
    uint16_t target_pulse = get_speech_for_U_D_servo3_4_D();
    uint16_t target_pulse2 = get_speech_for_L_R_servo3_4_L();
    uint16_t hold_time = get_hold_time_for_servo3_4();
    Step_t servo3_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO3"},
        {target_pulse2, transition_time_target, hold_time, "UP_SERVO3"}, 
    };
    start_servo_sequence(3, servo3_step, 2, 1, true, 1);

    Step_t servo4_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO4"},
        {target_pulse, transition_time_target, hold_time, "UP_SERVO4"}, 
    };
    start_servo_sequence(4, servo4_step, 2, 1, true, 1);
}

// 3/4号舵机共同控制眼球转动， 右上
void servo_3_4_right_up_action(void)
{
    uint16_t transition_time_target = get_speech_for_servo3_4();
    uint16_t transition_time_reset = get_speech_for_servo3_4();
    uint16_t target_pulse = get_speech_for_U_D_servo3_4_U();
    uint16_t target_pulse2 = get_speech_for_L_R_servo3_4_R();
    uint16_t hold_time = get_hold_time_for_servo3_4();
    Step_t servo3_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO3"},
        {target_pulse2, transition_time_target, hold_time, "UP_SERVO3"}, 
    };
    start_servo_sequence(3, servo3_step, 2, 1, true, 1);

    Step_t servo4_step[] = {
        {1500, transition_time_reset, 0, "UP_SERVO4"},
        {target_pulse, transition_time_target, hold_time, "UP_SERVO4"}, 
    };
    start_servo_sequence(4, servo4_step, 2, 1, true, 1);
}

// 3/4号舵机共同控制眼球转动， 右下
void servo_3_4_right_down_action(void)
{
    uint16_t transition_time_target = get_speech_for_servo3_4();
    uint16_t transition_time_reset = get_speech_for_servo3_4();
    uint16_t target_pulse = get_speech_for_U_D_servo3_4_D();
    uint16_t target_pulse2 = get_speech_for_L_R_servo3_4_R();
    uint16_t hold_time = get_hold_time_for_servo3_4();
    
    Step_t servo3_step[] = {
        {1500, transition_time_reset, 0, "RIGHT_UP_SERVO3"},
        {target_pulse2, transition_time_target, hold_time, "RIGHT_UP_SERVO3"}, 
    };
    start_servo_sequence(3, servo3_step, 2, 1, true, 1);

    Step_t servo4_step[] = {
        {1500, transition_time_reset, 0, "RIGHT_UP_SERVO4"},
        {target_pulse, transition_time_target, hold_time, "RIGHT_UP_SERVO4"}, 
    };
    start_servo_sequence(4, servo4_step, 2, 1, true, 1);
}



// 眼球转动 随机
void execute_random_eye_action(void) 
{
    // 生成0-99的随机数（100个可能值）
    uint8_t rand_val = rand() % 100;

    /* 权重分配：
     * - 左/右：各40% → 共80%
     * - 上/下/左上/左下/右上/右下：各3.33% → 共20%
     */
    if(rand_val < 20) {        // 20% 向左
        servo_L_R_left_action();
    } 
    else if(rand_val < 40) {   // 20% 向右
        servo_L_R_right_action();
    } 
    else {
        // 剩余20%分配给其他6个方向（实际使用3.33%×6=19.98%）
        switch((rand_val - 40) % 6) {
            case 0:  // 向上
                servo_U_D_up_action();
                break;
            case 1:  // 向下
                servo_U_D_down_action();
                break;
            case 2:  // 左上
                servo_3_4_left_up_action();
                break;
            case 3:  // 左下
                servo_3_4_left_down_action();
                break;
            case 4:  // 右上
                servo_3_4_right_up_action();
                break;
            case 5:  // 右下
                servo_3_4_right_down_action();
                break;
        }
    }
}

//眼球转动 左/右
void execute_L_R_eye_action(void) 
{
    // 生成0-99的随机数（100个可能值）
    uint8_t rand_val = rand() % 100;

    if(rand_val < 50) {        //
        servo_L_R_left_action();
    } 
    else if(rand_val < 100) {   // 
        servo_L_R_right_action();
    } 
}






//随机模式 5号舵机
static uint16_t get_servo5_mode(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val < 80) {        
        return 1;
    } else if(rand_val < 100) { 
        return 2; 
    }
    return 1;
}
//随机速率 5号舵机
static uint16_t get_transition_time_for_servo5(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        
        return 150;
    } else if(rand_val <= 40) { 
        return 180; 
    } else if(rand_val <= 60) { 
        return 210; 
    } else if(rand_val <= 80) { 
        return 250; 
    } else if(rand_val <= 100) { 
        return 300; 
    }
    return 150; 
}
/**
 * @brief 获取5号舵机加权随机脉冲值
 */
static uint16_t get_speech_for_servo5_pulse1(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {        // 0-29 → 30%
        return 600;
    } else if(rand_val <= 40) { // 30-79 → 50%
        return 750; 
    } else if(rand_val <= 60) { // 80-99 → 20%
        return 900;
    } else if(rand_val <= 80) { // 80-99 → 20%
        return 1050;
    } else if(rand_val <= 100) { // 80-99 → 20%
        return 1200;
    }
    return 600;
}
static uint16_t get_speech_for_servo5_pulse2(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val <= 20) {       
        return 1700;
    } else if(rand_val <= 40) { 
        return 1800;
    } else if(rand_val <= 60) { 
        return 1850;
    } else if(rand_val <= 80) { 
        return 1900;
    } else if(rand_val <= 100) { 
        return 1950; 
    }
    return 1700;
}
/**
 * @brief 
 * 模式1：1500 -> 1200(30%)    1500 -> 900(50%)    1500 -> 600(20%)    随机间隔2/3/4秒钟
 * 模式2：1500 -> 1800(70%)    1500 -> 2000(30%)        随机间隔3/4/5秒钟
 * @mode：模式选择
 */
void servo5_action(void)
{
    uint16_t mode = get_servo5_mode();
    uint16_t transition_time_target = get_transition_time_for_servo5();
    uint16_t transition_time_reset = get_transition_time_for_servo5();

    Step_t servo5_step[2] = {0};
    if(mode == 1){
        servo5_step[0].target_pulse = 1500;
        servo5_step[0].transition_time = transition_time_reset;
        servo5_step[0].name = "SERVO5_MODE1";

        servo5_step[1].target_pulse = get_speech_for_servo5_pulse1();
        servo5_step[1].transition_time = transition_time_target;
        servo5_step[1].name = "SERVO5_MODE1";
    }else if(mode == 2){
        servo5_step[0].target_pulse = 1500;
        servo5_step[0].transition_time = transition_time_reset;
        servo5_step[0].name = "SERVO5_MODE2";

        servo5_step[1].target_pulse = get_speech_for_servo5_pulse2();
        servo5_step[1].transition_time = transition_time_target;
        servo5_step[1].name = "SERVO5_MODE2";
    }
    servo5_step[0].hold_time = 0;
    servo5_step[1].hold_time = 0;

    // 启动连续动作序列（执行完自动停止）
    start_servo_sequence(5, servo5_step, 2, 1, true, 1);
}

/**
 * @brief 
 * 连续90秒无声音输出，进入休眠状态，直至唤醒或关机
 * 5号舵机 1500 -> 600 保持动作
 * 1/2/3/4舵机    复位
 */
void servo_sleep_action(void)
{
    // 5号舵机
    Step_t steps_servo5[] = {
        {600, 200, 0, "SLEEP_SERVO5"},
    };

    start_servo_sequence(5, steps_servo5, 1, 0, false, 1);

    reset_servo_sequence(1);
    reset_servo_sequence(2);
    reset_servo_sequence(3);
    reset_servo_sequence(4);
}

/* 开机成功动作 */
void servo_turn_on_action(void)
{
    reset_servo_sequence(2);
    reset_servo_sequence(3);
    reset_servo_sequence(4);

    Step_t steps_servo1[] = {
        {1100, 800, 0, "TURN_ON_SERVO1"},
    };
    start_servo_sequence(1, steps_servo1, 1, 0, false, 1);

    Step_t steps_servo5[] = {
        {1500, 800, 0, "TURN_ON_SERVO5"},
    };
    start_servo_sequence(5, steps_servo5, 1, 0, false, 1);
}


/* 关机动作 */
void servo_turn_off_action(void)
{
    reset_servo_sequence(2);
    reset_servo_sequence(3);
    reset_servo_sequence(4);

    Step_t steps_servo1[] = {
        {800, 800, 0, "TURN_OFF_SERVO1"},
    };
    start_servo_sequence(1, steps_servo1, 1, 0, false, 1);

    Step_t steps_servo5[] = {
        {600, 800, 0, "TURN_OFF_SERVO5"},
    };
    start_servo_sequence(5, steps_servo5, 1, 0, false, 1);
}




uint16_t expression_transition_time = 0;

//抿嘴微笑 1

//随机速率 抿嘴微笑 1
static uint16_t get_speech_for_expression(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val < 33) {        
        return 400;
    } else if(rand_val < 66) { 
        return 700; 
    } else if(rand_val < 100) { 
        return 1000; 
    }
    return 1000; 
}
static void servo_Smirk_sequence(void)
{
    uint16_t transition_time = get_speech_for_expression();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t steps_servo1[] = {
        {900, transition_time, 0, "Smirk1"}  
    };
    start_servo_sequence(1, steps_servo1, 1, 0, false, 1); // 执行1次

    // 2号舵机
    Step_t steps_servo2[] = {
        {1700, transition_time, 0, "Smirk1"}  
    };
    start_servo_sequence(2, steps_servo2, 1, 0, false, 1); // 执行1次

    // 5号舵机
    Step_t steps_servo5[] = {
        {1300, transition_time, 0, "Smirk1"}  
    };
    start_servo_sequence(5, steps_servo5, 1, 0, false, 1); // 执行1次
}

//张嘴微笑 1
static void servo_BroadSmile_sequence(void) 
{
    uint16_t transition_time = get_speech_for_expression();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t steps_servo1[] = {
        {1400, transition_time, 0, "BroadSmile1"}  
    };
    start_servo_sequence(1, steps_servo1, 1, 0, false, 1); // 执行1次

    // 2号舵机
    Step_t steps_servo2[] = {
        {1650, transition_time, 0, "BroadSmile1"}  
    };
    start_servo_sequence(2, steps_servo2, 1, 0, false, 1); // 执行1次

    // 5号舵机
    Step_t steps_servo5[] = {
        {1200, transition_time, 0, "BroadSmile1"}  
    };
    start_servo_sequence(5, steps_servo5, 1, 0, false, 1); // 执行1次
}


// 开心 大笑
void servo_Happy_sequence(void)
{
    uint8_t rand_val = rand() % 100; 
    if(rand_val < 50)
    {
        servo_Smirk_sequence();
    }
    else if(rand_val < 100)
    {
        servo_BroadSmile_sequence();
    }
}

void servo2_in_happy_action(void)
{
    uint16_t transition_time = get_speech_for_expression();
    expression_transition_time = transition_time;
    // 2号舵机
    Step_t steps_servo2[] = {
        {1600, transition_time, 0, "OpenMouthLaugh"}  
    };
    start_servo_sequence(2, steps_servo2, 1, 0, false, 1); // 执行1次
}

//惊讶 惊叹
static uint16_t get_speech_for_Surprised(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val < 25) {        
        return 200;
    } else if(rand_val < 50) { 
        return 400; 
    } else if(rand_val < 75) { 
        return 700; 
    } else if(rand_val < 100) { 
        return 1000; 
    }
    return 1000; 
}
static void servo_Surprised_sequence1(void)
{
    uint16_t transition_time = get_speech_for_Surprised();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t steps_servo1[] = {
        {1700, transition_time, 0, "Surprised"}  
    };
    start_servo_sequence(1, steps_servo1, 1, 0, false, 1);

    // 5号舵机
    Step_t steps_servo5[] = {
        {2000, transition_time, 0, "Surprised"}  
    };
    start_servo_sequence(5, steps_servo5, 1, 0, false, 1);
}

// 惊喜
static void servo_Surprised_sequence2(void)
{
    uint16_t transition_time = get_speech_for_expression();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t steps_servo1[] = {
        {1600, transition_time, 0, "Surprised"}  
    };
    start_servo_sequence(1, steps_servo1, 1, 0, false, 1);

    // 2号舵机
    Step_t steps_servo2[] = {
        {1700, transition_time, 0, "Surprised"}  
    };
    start_servo_sequence(2, steps_servo2, 1, 0, false, 1);

    // 5号舵机
    Step_t steps_servo5[] = {
        {2000, transition_time, 0, "Surprised"}  
    };
    start_servo_sequence(5, steps_servo5, 1, 0, false, 1);
}

void servo_surprised_sequence(void)
{
    uint8_t rand_val = rand() % 100; 
    if(rand_val < 50)
    {
        servo_Surprised_sequence1();
    }
    else if(rand_val < 100)
    {
        servo_Surprised_sequence2();
    }
}


// 为难 困惑 生气 不满
static void servo_Embarrassed1_sequence(void)
{
    uint16_t transition_time = get_speech_for_expression();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t steps_servo1[] = {
        {600, transition_time, 0, "Embarrassed"}
    };
    start_servo_sequence(1, steps_servo1, 1, 0, false, 1);

    // 3号舵机
    Step_t servo3_step[] = {
        {2100, transition_time, 0, "RIGHT_UP_SERVO3"}, 
    };
    start_servo_sequence(3, servo3_step, 1, 0, false, 1);

    // 4号舵机
    Step_t servo4_step[] = {
        {2000, transition_time, 0, "RIGHT_UP_SERVO4"}, 
    };
    start_servo_sequence(4, servo4_step, 1, 0, false, 1);

    // 5号舵机
    Step_t steps_servo5[] = {
        {1200, transition_time, 0, "Embarrassed"}  
    };
    start_servo_sequence(5, steps_servo5, 1, 0, false, 1);
}
static void servo_Embarrassed2_sequence(void)
{
    uint16_t transition_time = get_speech_for_expression();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t steps_servo1[] = {
        {500, transition_time, 0, "Embarrassed2"}
    };
    start_servo_sequence(1, steps_servo1, 1, 0, false, 1);

    // 2号舵机
    Step_t steps_servo2[] = {
        {900, transition_time, 0, "Embarrassed2"}
    };
    start_servo_sequence(2, steps_servo2, 1, 0, false, 1);

    // 5号舵机
    Step_t steps_servo5[] = {
        {1200, transition_time, 0, "Embarrassed2"}
    };
    start_servo_sequence(5, steps_servo5, 1, 0, false, 1);
}
void servo_Embarrassed_sequence(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 
    if(rand_val < 50) 
    {        
        servo_Embarrassed1_sequence();
    }
    else if(rand_val < 100) 
    {
        servo_Embarrassed2_sequence();
    }
}

// 沮丧 委屈
static uint16_t get_speech_for_Frustrated(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val < 50) {        
        return 200;
    } else if(rand_val < 80) { 
        return 400; 
    } else if(rand_val < 100) { 
        return 600; 
    }
    return 600; 
}
void servo_Frustrated_sequence(void) 
{
    uint16_t transition_time = get_speech_for_Frustrated();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t steps[] = {
        {800, transition_time, 0, "Frustrated"},
        {500, transition_time, 0, "Frustrated"}
    };
    start_servo_sequence(1, steps, 2, 1, true, 4);  // 循环执行4次

    // 4号舵机
    Step_t steps_servo4[] = {
        {1000, transition_time, 0, "Frustrated"}
    };
    start_servo_sequence(4, steps_servo4, 1, 0, false, 1);

    // 5号舵机
    Step_t steps_servo5[] = {
        {1200, transition_time, 0, "Frustrated"}
    };
    start_servo_sequence(5, steps_servo5, 1, 0, false, 1);
}

// 劳累 犯困
static uint16_t get_speech_for_Tired(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val < 50) {        
        return 1500;
    } else if(rand_val < 100) { 
        return 1000; 
    }
    return 1000; 
}
static void servo_Tired1_action(void) 
{
    uint16_t transition_time = get_speech_for_Tired();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t servo1_steps[] = 
    {
        {1100, transition_time, 0, "Tired"},   
        {2100, transition_time, 2000, "Tired"}
    };
    // 1号舵机配置（循环 1次）
    start_servo_sequence(1, servo1_steps, 2, 1, true, 1); 

    // 2号舵机
    Step_t servo2_steps[] = 
    {
        {1100, transition_time, 0, "Tired"},   
        {1600, transition_time, 2000, "Tired"}
    };
    // 2号舵机配置（循环 1次）
    start_servo_sequence(2, servo2_steps, 2, 1, true, 1); 

    // 5号舵机
    Step_t servo5_steps[] = 
    {
        {1500, transition_time, 0, "Tired"},
        {600, transition_time, 2000, "Tired"}
    };
    // 5号舵机配置（循环 1次）
    start_servo_sequence(5, servo5_steps, 2, 1, true, 1);
}
static void servo_Tired2_action(void) 
{
    expression_transition_time = 200;
    // 1号舵机
    Step_t servo1_steps[] = 
    {
        {900, 1000, 0, "Tired"},
        {1600, 1000, 0, "Tired"}
    };
    // 1号舵机配置（循环 3次）
    start_servo_sequence(1, servo1_steps, 2, 1, true, 3);  

    // 5号舵机
    Step_t servo5_steps[] = 
    {
        {1500, 1500, 1000, "Tired"},
        {600, 1500, 0, "Tired"}
    };
    // 5号舵机配置（循环 4次）
    start_servo_sequence(5, servo5_steps, 2, 1, true, 4);
}
void servo_Tired_action(void) 
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100;
    if(rand_val < 50)
    {
        servo_Tired1_action();
    }
    else if(rand_val < 100)
    {
        servo_Tired2_action();
    }
}


// 鄙视 看不起 不在意 
void servo_Disdainful_sequence(void)
{
    uint16_t transition_time = get_speech_for_expression();
    expression_transition_time = 400;
    uint8_t rand_val = rand() % 100;

    // 5号舵机
    Step_t steps_servo5[] = {
        {1200, 1500, 0, "Disdainful"},
        {1900, 200, 0, "Disdainful"},
        {1500, 200, 0, "Disdainful"},
        {600, 400, 0, "Disdainful"}
    };
    start_servo_sequence(5, steps_servo5, 4, 3, true, 1); // 执行1次
    
    if(rand_val < 50)
    {
        // 3号舵机
        Step_t servo3_step[] = {
            {2100, 2000, 3000, "RIGHT_UP_SERVO3"}, 
        };
        start_servo_sequence(3, servo3_step, 1, 0, false, 1);

        // 4号舵机
        Step_t servo4_step[] = {
            {2000, 2000, 3000, "RIGHT_UP_SERVO4"}, 
        };
        start_servo_sequence(4, servo4_step, 1, 0, false, 1);
    }
    else if(rand_val < 100)
    {
        // 2号舵机
        Step_t servo2_step[] = {
            {900, 1500, 3000, "LEFT_UP_SERVO2"}, 
        };
        start_servo_sequence(2, servo2_step, 1, 0, false, 1);

        // 3号舵机
        Step_t servo3_step[] = {
            {700, 2000, 3000, "LEFT_UP_SERVO3"}, 
        };
        start_servo_sequence(3, servo3_step, 1, 0, false, 1);

        // 4号舵机
        Step_t servo4_step[] = {
            {1900, 2000, 3000, "LEFT_UP_SERVO4"}, 
        };
        start_servo_sequence(4, servo4_step, 1, 0, false, 1);
    }

    // 1号舵机
    Step_t steps_servo1[] = {
        {800, transition_time, 0, "Disdainful"}
    };
    start_servo_sequence(1, steps_servo1, 1, 0, false, 1); // 执行1次
}

// 卖萌
static void servo_Cute1_action(void) 
{
    // 1号舵机
    Step_t servo1_steps[] = 
    {
        {1100, 180, 0, "Cute"},
        {500, 180, 0, "Cute"}
    };
    start_servo_sequence(1, servo1_steps, 2, 1, true, 4); 

    // 2号舵机
    Step_t servo2_step[] = {
        {1100, 180, 0, "Cute"},
        {800, 180, 0, "Cute"}, 
    };
    start_servo_sequence(2, servo2_step, 2, 1, true, 3); 

    // 5号舵机
    Step_t servo5_step[] = {
        {1500, 180, 0, "Cute"}, 
        {600, 500, 1500, "Cute"}, 
    };
    start_servo_sequence(5, servo5_step, 2, 1, true, 1); 
}
static void servo_Cute2_action(void) 
{
    // 5号舵机
    Step_t servo5_steps[] = 
    {
        {1500, 180, 0, "Cute"},  
        {600, 180, 0, "Cute"}     
    };
    start_servo_sequence(5, servo5_steps, 2, 1, true, 3); 

    // 2号舵机
    Step_t servo2_step[] = {
        {1100, 180, 0, "Cute"}, 
        {800, 180, 0, "Cute"}, 
    };
    start_servo_sequence(2, servo2_step, 2, 1, true, 3); 
}
static uint16_t get_speech_for_Cute3(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val < 33) {        
        return 200;
    } else if(rand_val < 66) { 
        return 300; 
    } else if(rand_val < 100) { 
        return 400; 
    }
    return 200; 
}
static void servo_Cute3_action(void) 
{
    uint16_t transition_time = get_speech_for_Cute3();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t servo1_steps[] = 
    {
        {1100, transition_time, 0, "Cute"},  
        {1500, transition_time, 2000, "Cute"}     
    };
    start_servo_sequence(1, servo1_steps, 2, 1, true, 1); 

    // 5号舵机
    Step_t servo5_step[] = {
        {1500, transition_time, 0, "Cute"}, 
        {2000, transition_time, 0, "Cute"}, 
    };
    start_servo_sequence(5, servo5_step, 2, 1, true, 3); 
}
void servo_Cute_action(void) 
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100;
    if(rand_val < 33)
    {
        servo_Cute1_action();
    }
    else if(rand_val < 66)
    {
        servo_Cute2_action();
    }
    else if(rand_val < 100)
    {
        servo_Cute3_action();
    }
}

void servo_wise_action(uint16_t target_angle)
{
    Step_t servo3_steps[] = 
    {
        {target_angle, 180, 0, "wise"},
    };
    start_servo_sequence(3, servo3_steps, 1, 0, false, 1); 
}

// 眼球顺时针转动，后逆时针转动（包含回中动作）
void clockwise_rotation(uint16_t transition_time) 
{
    Step_t servo3_steps[] = 
    {
        {1500, transition_time, 0, "Quirky"},       //向上
        {700, transition_time, 0, "Quirky"},        //左上
        {700, transition_time, 0, "Quirky"},        //左
        {700, transition_time, 0, "Quirky"},        //左下
        {1500, transition_time, 0, "Quirky"},        //下
        {2100, transition_time, 0, "Quirky"},        //右下
        {2100, transition_time, 0, "Quirky"},        //右
        {2100, transition_time, 0, "Quirky"},        //右上
        {1500, transition_time, 0, "Quirky"},       //向上
    };

    Step_t servo4_steps[] = 
    {
        {1900, transition_time, 0, "Quirky"},       //向上
        {1900, transition_time, 0, "Quirky"},        //左上
        {1500, transition_time, 0, "Quirky"},        //左
        {1100, transition_time, 0, "Quirky"},        //左下
        {1100, transition_time, 0, "Quirky"},        //下
        {1100, transition_time, 0, "Quirky"},        //右下
        {1500, transition_time, 0, "Quirky"},        //右
        {1900, transition_time, 0, "Quirky"},        //右上
        {1900, transition_time, 0, "Quirky"},       //向上
    };

    start_servo_sequence(3, servo3_steps, 9, 0, true, 1); 
    start_servo_sequence(4, servo4_steps, 9, 0, true, 1); 
}

// 古灵精怪（完成 修改需确认）
static uint16_t get_speech_for_Quirky(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val < 50) {        
        return 200;
    } else if(rand_val < 100) { 
        return 300; 
    } 
    return 200; 
}

static void servo_Quirky_action1(void) 
{
    uint16_t transition_time = get_speech_for_Quirky();
    expression_transition_time = transition_time;
    clockwise_rotation(transition_time);   //眼球顺时针转动，后逆时针转动

    // 5号舵机
    Step_t steps[] = {
        {600, transition_time, 0, "Quirky"},          // 快速到600μs
        {1500, transition_time, 0, "Quirky"},         // 回位（3次循环）
        {600, transition_time, 0, "Quirky"},
        {1500, transition_time, 0, "Quirky"},
        {600, transition_time, 0, "Quirky"},
        {1500, transition_time, 0, "Quirky"},          
        {2000, transition_time, 1000, "Quirky"},      // 过渡到2000μs,保持1秒
        {1500, transition_time, 0, "Quirky"}          // 最终回位
    };
    start_servo_sequence(5, steps, 8, 0, false, 1); // 单次执行（修改需确认 是否需要循环）
}

static void servo_Quirky_action2(void) 
{
    expression_transition_time = 300;
    // 1号舵机
    Step_t servo1_steps[] = 
    {
        {1100, 800, 0, "Quirky"},
        {1800, 800, 1000, "Quirky"},
    };
    start_servo_sequence(1, servo1_steps, 2, 0, true, 1); 

    // 2号舵机
    Step_t servo2_steps[] = 
    {
        {1500, 300, 0, "Quirky"},
        {850, 300, 0, "Quirky"},
    };
    start_servo_sequence(2, servo2_steps, 2, 1, true, 4); 

    // 5号舵机
    Step_t servo5_steps[] = 
    {
        {1500, 200, 0, "Quirky"},
        {2000, 200, 1500, "Quirky"},
    };
    start_servo_sequence(5, servo5_steps, 2, 0, true, 1); 
}

void servo_Quirky_action(void) 
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100;
    if(rand_val < 50)
    {
        servo_Quirky_action1();
    }
    else if(rand_val < 100)
    {
        servo_Quirky_action2();
    }
}


// 自信 坚定 认可
static uint16_t get_speech_for_Confident(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100; 

    // 加权判断（避免浮点运算）
    if(rand_val < 33) {        
        return 200;
    } else if(rand_val < 66) { 
        return 400; 
    } else if(rand_val < 100) { 
        return 600; 
    }
    return 200; 
}
static void servo_Confident_action2(void) 
{
    uint16_t transition_time = get_speech_for_Confident();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t servo1_steps[] = 
    {
        {1100, transition_time, 0, "Confident"},  
        {500, transition_time, 2000, "Confident"}
    };
    start_servo_sequence(1, servo1_steps, 2, 1, true, 1); 

    // 2号舵机
    Step_t servo2_step[] = {
        {1100, transition_time, 0, "Confident"}, 
        {900, transition_time, 2000, "Confident"}, 
    };
    start_servo_sequence(2, servo2_step, 2, 1, true, 1); 

    // 4号舵机
    Step_t servo4_step[] = {
        {1500, transition_time, 0, "Confident"}, 
        {1100, transition_time, 1000, "Confident"}, 
    };
    start_servo_sequence(4, servo4_step, 2, 1, true, 1); 
    
    // 5号舵机
    Step_t servo5_step[] = {
        {1500, transition_time, 0, "Confident"}, 
        {1200, transition_time, 1000, "Confident"}, 
    };
    start_servo_sequence(5, servo5_step, 2, 1, true, 1); 
}
static void servo_Confident_action1(void) 
{
    uint16_t transition_time = get_speech_for_Confident();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t servo1_steps[] = 
    {
        {1100, transition_time, 0, "Confident"},  
        {500, transition_time, 2000, "Confident"}
    };
    start_servo_sequence(1, servo1_steps, 2, 1, true, 1); 

    // 2号舵机
    Step_t servo2_step[] = {
        {1100, transition_time, 0, "Confident"}, 
        {900, transition_time, 2000, "Confident"}, 
    };
    start_servo_sequence(2, servo2_step, 2, 1, true, 1); 

    // 5号舵机
    Step_t servo5_step[] = {
        {1500, transition_time, 0, "Confident"}, 
        {2000, transition_time, 2000, "Confident"}, 
    };
    start_servo_sequence(5, servo5_step, 2, 1, true, 1); 
}

void servo_Confident_action(void) 
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100;
    if(rand_val < 50)
    {
        servo_Confident_action1();
    }
    else if(rand_val < 100)
    {
        servo_Confident_action2();
    }
}

//可以睡觉了 唤醒后还原
void servo_Sleep2_sequence(void)
{
    uint16_t transition_time = get_speech_for_expression();
    expression_transition_time = transition_time;

    // 1号舵机
    Step_t steps_servo1[] = {
        {900, transition_time, 0, "Sleep2"}
    };
    start_servo_sequence(1, steps_servo1, 1, 0, false, 1); // 执行1次

    // 5号舵机
    Step_t steps_servo5[] = {
        {600, transition_time, 0, "Sleep2"}
    };
    start_servo_sequence(5, steps_servo5, 1, 0, false, 1); // 执行1次

    reset_servo_sequence(2);
    reset_servo_sequence(3);
    reset_servo_sequence(4);
}

//全部还原
void reset_All_sequence(void)
{
    reset_servo_sequence(1);
    reset_servo_sequence(2);
    reset_servo_sequence(3);
    reset_servo_sequence(4);
    reset_servo_sequence(5);
}

void stop_All_sequence(void)
{
    stop_servo_sequence(1);
    stop_servo_sequence(2);
    stop_servo_sequence(3);
    stop_servo_sequence(4);
    stop_servo_sequence(5);
}

void reset_All_sequence_for_transition_time(uint16_t transition_time)
{
    Step_t expression_init[] = {
        {1100, transition_time, 0, "expression_reset"}, 
        {1100, transition_time, 0, "expression_reset"}, 
        {1500, transition_time, 0, "expression_reset"}, 
        {1500, transition_time, 0, "expression_reset"}, 
        {1500, transition_time, 0, "expression_reset"}, 
    };

    start_servo_sequence(1, &expression_init[0], 1, 0, false, 1);
    start_servo_sequence(2, &expression_init[1], 1, 0, false, 1);
    start_servo_sequence(3, &expression_init[2], 1, 0, false, 1);
    start_servo_sequence(4, &expression_init[3], 1, 0, false, 1);
    start_servo_sequence(5, &expression_init[4], 1, 0, false, 1);
}

void reset_sequence_for_transition_time(uint16_t transition_time, uint8_t servo_num)
{
    Step_t expression_init[] = {
        {1100, transition_time, 0, "expression_reset"}, 
        {1100, transition_time, 0, "expression_reset"}, 
        {1500, transition_time, 0, "expression_reset"}, 
        {1500, transition_time, 0, "expression_reset"}, 
        {1500, transition_time, 0, "expression_reset"}, 
    };

    start_servo_sequence(servo_num, &expression_init[servo_num-1], 1, 0, false, 1);
}



/* 2025-10-29 新动作 */
uint16_t get_pulse_for_open_mouth(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100;
    if(rand_val <= 33) {        
        return 1600;
    } else if(rand_val <= 66) { 
        return 1700; 
    } else if(rand_val <= 100) { 
        return 1800; 
    }
    return 1600;
}
uint16_t get_transition_for_new_action(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100;
    if(rand_val <= 20) {        
        return 180;
    } else if(rand_val <= 40) { 
        return 230; 
    } else if(rand_val <= 60) { 
        return 280; 
    } else if(rand_val <= 80) { 
        return 330; 
    } else if(rand_val <= 100) { 
        return 380; 
    }
    return 180;
}

/* 张开嘴巴 */
void servo_open_mouth_action(void)
{
    uint16_t transition_time = get_transition_for_new_action();
    uint16_t target_pulse = get_pulse_for_open_mouth();
    // 1号舵机
    Step_t servo1_steps[] = {
        {target_pulse, transition_time, 0, "OpenMouth"},
    };
    start_servo_sequence(1, servo1_steps, 1, 0, false, 1);
}

uint16_t get_pulse_for_close_mouth(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100;
    if(rand_val <= 33) {        
        return 600;
    } else if(rand_val <= 66) { 
        return 700; 
    } else if(rand_val <= 100) { 
        return 800; 
    }
    return 600;
}
/* 闭上嘴巴 */
void servo_close_mouth_action(void)
{
    uint16_t transition_time = get_transition_for_new_action();
    uint16_t target_pulse = get_pulse_for_close_mouth();
    // 1号舵机
    Step_t servo1_steps[] = {
        {target_pulse, transition_time, 0, "CloseMouth"},
    };
    start_servo_sequence(1, servo1_steps, 1, 0, false, 1);
}

/* 获取次数 */
uint8_t get_count_for_move_new_action(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100;
    if(rand_val <= 33) {        
        return 1;
    } else if(rand_val <= 66) { 
        return 2; 
    } else if(rand_val <= 100) { 
        return 3; 
    }
    return 1;
}
uint16_t get_pulse_for_move_nose(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100;
    if(rand_val <= 25) {        
        return 700;
    } else if(rand_val <= 50) { 
        return 800; 
    } else if(rand_val <= 75) { 
        return 900; 
    } else if(rand_val <= 100) { 
        return 1000; 
    }    
    return 700;
}
/* 动一下鼻子，来回动随机1-3次后回位 */
void servo_move_nose_action(void)
{
    uint8_t count = get_count_for_move_new_action();
    uint16_t transition_time = get_transition_for_new_action();
    uint16_t target_pulse = get_pulse_for_move_nose();
    // 2号舵机
    Step_t servo2_steps[] = {
        {1100, transition_time, 0, "Nose"},
        {target_pulse, transition_time, 0, "Nose"},
    };
    start_servo_sequence(2, servo2_steps, 2, 1, true, count+1);
}

/* 翻白眼，到位保持不动 */
void servo_flip_eye_action(void)
{
    uint8_t rand_val = rand() % 100;
    uint16_t transition_time_target = get_transition_for_new_action();
    uint16_t transition_time_reset = get_transition_for_new_action();
    if(rand_val <= 50) {            /* 向右斜上 */     
        Step_t servo3_step[] = {
            {2100, transition_time_target, 200, "UP_SERVO3"}, 
        };
        start_servo_sequence(3, servo3_step, 1, 0, false, 1);
    
        Step_t servo4_step[] = {
            {1900, transition_time_target, 200, "UP_SERVO4"}, 
        };
        start_servo_sequence(4, servo4_step, 1, 0, false, 1);
    } else if(rand_val <= 100) {    /* 向左斜上 */
        Step_t servo3_step[] = {
            {900, transition_time_target, 200, "UP_SERVO3"}, 
        };
        start_servo_sequence(3, servo3_step, 1, 0, false, 1);
    
        Step_t servo4_step[] = {
            {1900, transition_time_target, 200, "UP_SERVO4"}, 
        };
        start_servo_sequence(4, servo4_step, 1, 0, false, 1);
    }
}
/* 向上看，到位保持不动 */
void servo_up_eye_action(void)
{
    uint16_t transition_time = get_transition_for_new_action();
    // 4号舵机
    Step_t servo4_steps[] = {
        {1900, transition_time, 0, "UP_SERVO4"},
    };
    start_servo_sequence(4, servo4_steps, 1, 0, false, 1);
}
/* 向下看，到位保持不动 */
void servo_down_eye_action(void)
{
    uint16_t transition_time = get_transition_for_new_action();
    // 4号舵机
    Step_t servo4_steps[] = {
        {1100, transition_time, 0, "DOWN_SERVO4"},
    };
    start_servo_sequence(4, servo4_steps, 1, 0, false, 1);
}
/* 向左看，到位保持不动 */
void servo_left_eye_action(void)
{
    uint16_t transition_time = get_transition_for_new_action();
    // 3号舵机
    Step_t servo3_steps[] = {
        {900, transition_time, 0, "LEFT_SERVO3"},
    };
    start_servo_sequence(3, servo3_steps, 1, 0, false, 1);
}
/* 向右看，到位保持不动 */
void servo_right_eye_action(void)
{
    uint16_t transition_time = get_transition_for_new_action();
    // 3号舵机
    Step_t servo3_steps[] = {
        {2100, transition_time, 0, "RIGHT_SERVO3"},
    };
    start_servo_sequence(3, servo3_steps, 1, 0, false, 1);
}
/* 闭上眼睛，到位保持不动 */
void servo_close_eye_action(void)
{
    uint16_t transition_time = get_transition_for_new_action();
    // 5号舵机
    Step_t servo5_steps[] = {
        {600, transition_time, 0, "CloseEye"},
    };
    start_servo_sequence(5, servo5_steps, 1, 0, false, 1);
}

/* 眨眼睛 */
void servo_blink_eye_action(void)
{
    uint8_t count = get_count_for_move_new_action();
    // 5号舵机
    Step_t servo5_steps[] = {
        {1500, 150, 0, "BlinkEye"},
        {600, 150, 0, "BlinkEye"},
    };
    start_servo_sequence(5, servo5_steps, 2, 1, true, count+1);
}

uint16_t get_pulse_for_move_brow(void)
{
    // 生成0-99范围的随机数（包含100个可能值）
    uint8_t rand_val = rand() % 100;
    if(rand_val <= 20) {        
        return 1600;
    } else if(rand_val <= 40) { 
        return 1700; 
    } else if(rand_val <= 60) { 
        return 1800; 
    } else if(rand_val <= 80) { 
        return 1900; 
    } else if(rand_val <= 100) { 
        return 2000; 
    }
    return 1600;
}
/* 动眉毛 */
void servo_move_brow_action(void)
{
    uint8_t count = get_count_for_move_new_action();
    uint16_t transition_time = get_transition_for_new_action();
    uint16_t target_pulse = get_pulse_for_move_brow();
    // 5号舵机
    Step_t servo5_steps[] = {
        {1500, transition_time, 0, "MoveBrow"},
        {target_pulse, transition_time, 0, "MoveBrow"},
    };
    start_servo_sequence(5, servo5_steps, 2, 1, true, count+1);
}

/**
 * @brief 慢慢睁眼表情
 */
void servo_GradualOpenEyes_action(void)
{
    const uint32_t stage1_transition_ms = 600;
    const uint32_t stage1_hold_ms = 400;
    const uint32_t stage2_part1_transition_ms = 1500;
    const uint32_t stage2_part1_hold_ms = 200;
    const uint32_t stage2_part2_transition_ms = 1150;
    const uint32_t stage2_part2_hold_ms = 400;
    const uint32_t stage3_transition_ms = 400;
    
    Step_t servo5_half_closed[] = {
        {900, stage1_transition_ms, stage1_hold_ms, "HalfClosed"}
    };
    start_servo_sequence(5, servo5_half_closed, 1, 0, false, 1);
    vTaskDelay(pdMS_TO_TICKS(stage1_transition_ms + stage1_hold_ms));
    
    Step_t servo5_open_part1[] = {
        {1200, stage2_part1_transition_ms, stage2_part1_hold_ms, "EyesOpenPart1"}
    };
    start_servo_sequence(5, servo5_open_part1, 1, 0, false, 1);
    vTaskDelay(pdMS_TO_TICKS(stage2_part1_transition_ms + stage2_part1_hold_ms));
    
    Step_t servo5_open_part2[] = {
        {1500, stage2_part2_transition_ms, stage2_part2_hold_ms, "EyesOpenPart2"}
    };
    start_servo_sequence(5, servo5_open_part2, 1, 0, false, 1);
    vTaskDelay(pdMS_TO_TICKS(stage2_part2_transition_ms + stage2_part2_hold_ms));
    
    reset_servo_sequence(5);
    vTaskDelay(pdMS_TO_TICKS(stage3_transition_ms));
}

/**
 * @brief 偷看表情
 */
void servo_Peek_action(void)
{
    const uint32_t stage0_transition_ms = 300;
    const uint32_t stage0_hold_ms = 200;
    const uint32_t stage1_transition_ms = 500;
    const uint32_t stage1_hold_ms = 400;
    const uint32_t stage2_close_transition_ms = 800;
    const uint32_t close_hold_ms = 800;
    const uint32_t open_duration_ms = 1500;
    const uint32_t slow_transition_ms = close_hold_ms * 2;
    const uint32_t fast_transition_ms = open_duration_ms;
    const uint32_t stage2_peek_hold_ms = 1000;
    const uint32_t stage3_transition_ms = 400;
    
    Step_t servo3_center[] = {{1500, stage0_transition_ms, stage0_hold_ms, "CenterX"}};
    start_servo_sequence(3, servo3_center, 1, 0, false, 1);
    Step_t servo4_center[] = {{1500, stage0_transition_ms, stage0_hold_ms, "CenterY"}};
    start_servo_sequence(4, servo4_center, 1, 0, false, 1);
    vTaskDelay(pdMS_TO_TICKS(stage0_transition_ms + stage0_hold_ms));
    
    bool go_left = (rand() % 2) == 0;
    
    if (go_left) {
        Step_t left_step[] = {{700, stage1_transition_ms, stage1_hold_ms, "LookLeft"}};
        start_servo_sequence(3, left_step, 1, 0, false, 1);
        Step_t center_step[] = {{1500, stage1_transition_ms, stage1_hold_ms, "CenterY"}};
        start_servo_sequence(4, center_step, 1, 0, false, 1);
    } else {
        Step_t right_step[] = {{2100, stage1_transition_ms, stage1_hold_ms, "LookRight"}};
        start_servo_sequence(3, right_step, 1, 0, false, 1);
        Step_t center_step[] = {{1500, stage1_transition_ms, stage1_hold_ms, "CenterY"}};
        start_servo_sequence(4, center_step, 1, 0, false, 1);
    }
    
    Step_t servo5_open_stage1[] = {{1500, stage1_transition_ms, stage1_hold_ms, "EyeOpen"}};
    start_servo_sequence(5, servo5_open_stage1, 1, 0, false, 1);
    vTaskDelay(pdMS_TO_TICKS(stage1_transition_ms + stage1_hold_ms));
    
    Step_t servo5_close[] = {{500, stage2_close_transition_ms, stage2_close_transition_ms, "EyeClosed"}};
    start_servo_sequence(5, servo5_close, 1, 0, false, 1);
    vTaskDelay(pdMS_TO_TICKS(stage2_close_transition_ms));
    
    if (go_left) {
        Step_t servo3_step[] = {{2100, slow_transition_ms + fast_transition_ms, stage2_peek_hold_ms, "PeekRight"}};
        start_servo_sequence(3, servo3_step, 1, 0, false, 1);
        Step_t servo4_step[] = {{1900, slow_transition_ms + fast_transition_ms, stage2_peek_hold_ms, "PeekUp"}};
        start_servo_sequence(4, servo4_step, 1, 0, false, 1);
    } else {
        Step_t servo3_step[] = {{700, slow_transition_ms + fast_transition_ms, stage2_peek_hold_ms, "PeekLeft"}};
        start_servo_sequence(3, servo3_step, 1, 0, false, 1);
        Step_t servo4_step[] = {{1900, slow_transition_ms + fast_transition_ms, stage2_peek_hold_ms, "PeekUp"}};
        start_servo_sequence(4, servo4_step, 1, 0, false, 1);
    }
    
    vTaskDelay(pdMS_TO_TICKS(close_hold_ms));
    
    Step_t servo5_open_stage2[] = {{1500, open_duration_ms, stage2_peek_hold_ms, "QuickOpen"}};
    start_servo_sequence(5, servo5_open_stage2, 1, 0, false, 1);
    vTaskDelay(pdMS_TO_TICKS(open_duration_ms + stage2_peek_hold_ms));
    
    reset_servo_sequence(3);
    reset_servo_sequence(4);
    reset_servo_sequence(5);
    vTaskDelay(pdMS_TO_TICKS(stage3_transition_ms));
}
