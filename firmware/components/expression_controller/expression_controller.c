#include "expression_controller.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "string.h"
#include "qmsd_motor.h"

#define EXPRESSION_EXECUTE_TIME_MS 5000
#define DELAY_AFTER_RESET_MS 2000

typedef struct {
    const char* name;
    void (*action)(void);
} ExpressionItem_t;

// 手动排序的表情列表，确保同部位不连续
static const ExpressionItem_t expression_list[] = {
    {"Sleepy", servo_Tired_action},
    {"Happy", servo_Happy_sequence},
    {"GradualOpenEyes", servo_GradualOpenEyes_action},
    {"张开嘴巴", servo_open_mouth_action},
    {"Peek", servo_Peek_action},
    {"Angry", servo_Embarrassed_sequence},
    {"翻个白眼", servo_flip_eye_action},
    {"Surprised", servo_surprised_sequence},
    {"眼睛向上", servo_up_eye_action},
    {"闭上嘴巴", servo_close_mouth_action},
    {"眼睛向下", servo_down_eye_action},
    {"Disdain", servo_Disdainful_sequence},
    {"眼睛向左", servo_left_eye_action},
    {"动一下鼻子", servo_move_nose_action},
    {"眼睛向右", servo_right_eye_action},
    {"Cute", servo_Cute_action},
    {"闭上眼睛", servo_close_eye_action},
    {"动一下眉毛", servo_move_brow_action},
    {"眨一下眼睛", servo_blink_eye_action},
    {"Confident", servo_Confident_action},
    {"Aggrieved", servo_Frustrated_sequence},
    {"Quirky", servo_Quirky_action},
};

#define EXPRESSION_COUNT (sizeof(expression_list) / sizeof(expression_list[0]))

static TaskHandle_t s_loop_task_handle = NULL;
static bool s_running = false;

static void reset_all_servos(void) {
    Step_t servo1_close[] = {{700, 500, 0, "MouthClosed"}};
    start_servo_sequence(1, servo1_close, 1, 0, false, 1);
    
    for (int i = 2; i <= 5; i++) {
        reset_servo_sequence(i);
    }
    vTaskDelay(pdMS_TO_TICKS(500));
}

static void expression_loop_task(void* arg) {
    while (s_running) {
        for (int i = 0; i < EXPRESSION_COUNT; i++) {
            if (!s_running) break;
            
            printf("执行表情: %s\n", expression_list[i].name);
            expression_list[i].action();
            vTaskDelay(pdMS_TO_TICKS(EXPRESSION_EXECUTE_TIME_MS));
            
            printf("表情完成，舵机回中...\n");
            reset_all_servos();
            
            printf("保持回中状态%d秒...\n", DELAY_AFTER_RESET_MS / 1000);
            vTaskDelay(pdMS_TO_TICKS(DELAY_AFTER_RESET_MS));
        }
    }
    
    s_loop_task_handle = NULL;
    vTaskDelete(NULL);
}

void expression_controller_init(void) {
}

void expression_controller_start_loop_task(void) {
    if (s_loop_task_handle == NULL && !s_running) {
        s_running = true;
        xTaskCreate(expression_loop_task, "expression_loop", 4096, NULL, 5, &s_loop_task_handle);
    }
}

void expression_controller_stop_loop_task(void) {
    s_running = false;
    if (s_loop_task_handle != NULL) {
        vTaskDelete(s_loop_task_handle);
        s_loop_task_handle = NULL;
    }
}