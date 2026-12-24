/**
 * @file runing_motor.h
 * @brief 运行电机控制模块头文件
 * @details 定义了电机状态、命令类型和相关控制接口
 */

#ifndef __RUNING_MOTOR_H__
#define __RUNING_MOTOR_H__

/* 舵机驱动函数声明 */
#include "qmsd_motor.h"

/**
 * @brief 电机状态枚举
 * @details 定义了电机可能处于的各种状态
 */
typedef enum {
    MOTOR_STATE_ERROR = -1,         ///< 错误状态
    MOTOR_STATE_IDLE = 0,           ///< 空闲状态
    MOTOR_STATE_PLAYER_ING,         ///< 说话中（有声音输出）
    MOTOR_STATE_SILENT_ING,         ///< 静默中（无声音输出）
    MOTOR_STATE_TURN_ON,            ///< 开机动作
    MOTOR_STATE_TURN_OFF,           ///< 关机动作
    MOTOR_STATE_SLEEP_ING,          ///< 睡眠动作
    MOTOR_STATE_EXPRESSION,         ///< 特殊表情
    MOTOR_STATE_RESET_ALL_MOTOR,    ///< 复位所有舵机

    MOTOR_STATE_MAX,                ///< 最大状态数
} MotorState;

/**
 * @brief 电机命令类型枚举
 * @details 定义了可以发送给电机的命令类型
 */
typedef enum {
    CMD_SET_STATE,          ///< 设置舵机状态
    CMD_SET_EXPRESSION,     ///< 设置表情
    CMD_RESET_ALL           ///< 复位所有舵机
} MotorCmdType;

/**
 * @brief 电机命令结构体
 * @details 用于封装发送给电机的命令数据
 */
typedef struct {
    MotorCmdType type;      ///< 命令类型
    union {
        MotorState state;   ///< 状态值（当type为CMD_SET_STATE时使用）
        struct {
            char expr_name[32];     ///< 表情名称
            uint32_t duration_ms;   ///< 持续时间（毫秒）
        };
    } data;                 ///< 命令数据
} MotorCommand;

/**
 * @brief 初始化运行电机
 * @details 初始化电机控制模块，包括硬件初始化和状态初始化
 */
void qmsd_runing_motor_init(void);

/**
 * @brief 设置电机状态
 * @param new_state 新的电机状态
 * @details 将电机切换到指定状态，并执行相应的动作
 */
void qmsd_motor_set_state(MotorState new_state);

/**
 * @brief 设置表情
 * @param expr_name 表情名称
 * @details 执行指定的表情动作
 */
 void qmsd_motor_set_expression(const char* expr_name, uint32_t duration_ms);

/**
 * @brief 复位所有舵机
 * @details 将所有舵机恢复到初始位置
 */
void qmsd_motor_reset_all(void);

/**
 * @brief 自动设置电机状态
 * @param type 命令类型
 * @param new_state 新的电机状态
 * @param expr_name 表情名称（当type为CMD_SET_EXPRESSION时使用）
 * @details 根据命令类型自动设置电机状态或表情
 */
void qmsd_motor_set_status_auto(MotorCmdType type, MotorState new_state, const char* expr_name);

MotorState qmsd_motor_get_state(void);
bool qmsd_motor_expression_pending(void);
// Explicit cloud actions yield to voice input, power and reset.
bool qmsd_motor_queue_action(const char *name, uint32_t duration_ms);
bool qmsd_motor_action_protected(void);
void qmsd_motor_interrupt_action(void);

/**
 * @brief 锁定电机
 * @details 锁定电机，禁止电机动作
 */
void qmsd_motor_lock(void);

/**
 * @brief 解锁电机
 * @details 解锁电机，允许电机动作
 */
void qmsd_motor_unlock(void);

/**
 * @brief 获取电机锁定状态
 * @details 获取电机锁定状态
 */
bool qmsd_motor_get_lock_status(void);

#endif // __RUNING_MOTOR_H__
