#pragma once

#include "esp_bit_defs.h"

// 等待后台回复，播放回复音频 优先级大于 设备收声状态
typedef enum {
    CHAT_STATUS_IDLE = BIT(10),              //　设备在空闲状态
    CHAT_STATUS_WAIT_VAD = BIT(11),          //  设备等待人声输入
    CHAT_STATUS_IN_VAD = BIT(12),            //　设备在收声状态
    CHAT_STATUS_END_VAD_DELAY = BIT(13),     //  设备在收声后，会延迟一段时间再开启下一次收声
    CHAT_STATUS_WAIT_RESPONSE = BIT(14),     //　设备等待后台流式回复
    CHAT_STATUS_IN_RESPONSE = BIT(15),        //　设备网络流式请求中
    CHAT_STATUS_IN_TEXT_RESPONSE = BIT(16),   //　设备网络文本回复中
    CHAT_STATUS_IN_MP3_RESPONSE = BIT(17),    //　设备网络MP3回复中
    CHAT_STATUS_IN_AUDIO_RESPONSE = BIT(18),  //　设备在播放MP3音频回复
    CHAT_STATUS_RESPONSE_FINISH = BIT(19),    //　设备网络请求结束
} chat_cont_status_t;

/**
 * @brief 初始化对话系统
 * 
 * 初始化对话所需的各项资源，包括:
 * - 创建事件组用于对话控制
 * - 初始化音频请求系统
 * - 设置TTS和MP3回调函数
 */
void chat_conversation_init();

/**
 * @brief 获取当前对话系统状态
 * 
 * @return chat_cont_status_t 返回当前对话状态枚举值
 */
chat_cont_status_t chat_cont_get_status();

/**
 * @brief 设置对话系统为不活跃状态
 * 
 * 强制停止当前对话，包括:
 * - 停止所有音频请求
 * - 停止音频播放
 * - 设置系统为不可唤醒状态
 */
void chat_set_inactive();

/**
 * @brief 设置对话退出标志
 * 
 * 标记当前对话需要退出，系统会在合适的时机结束对话
 */
void chat_set_conversation_exit();

/**
 * @brief 开始单次对话模式
 * 
 * 触发单次对话开始事件，系统将进入单次对话模式
 */
void chat_single_start();

/**
 * @brief 结束单次对话模式
 * 
 * 触发单次对话结束事件，系统将结束当前对话
 */
void chat_single_end();

/**
 * @brief 开始连续对话模式
 * 
 * 触发连续对话开始事件，系统将进入连续对话模式
 */
void chat_continuous_start();

/**
 * @brief 结束连续对话模式
 * 
 * 触发连续对话结束事件，系统将结束连续对话模式
 */
void chat_continuous_end();

/**
 * @brief 检查对话是否处于活跃状态
 * 
 * @return uint8_t 如果对话处于活跃状态返回1，否则返回0
 */
uint8_t chat_is_active();

/** 用户唤醒、说话或发出命令时递增；供弹幕播报识别抢占。 */
uint32_t chat_user_activity_seq(void);

/**
 * @brief 人工完整 busy：唤醒/收声 → 等待模型 → 接收 → 实际播放 → 完成/失败/退出。
 *
 * 不能用 chat_is_active() 代替：单次录音结束后 chat_active 会先归零，
 * 但人工回答还没播完，此时普通音频仍然不允许出声。
 */
uint8_t chat_manual_busy(void);

/** @brief 人工阶段名，供 /device/state 上报：idle / listening / waiting_model / answering。 */
const char *chat_manual_phase(void);

/**
 * @brief 检查对话是否处于连续对话状态
 * 
 * @return uint8_t 如果对话处于连续对话状态返回1，否则返回0
 */
uint8_t chat_is_continuous();

/**
 * @brief 设置WiFi有效性
 * 
 * 设置WiFi有效性标志，用于判断是否需要进行网络连接
 * 
 * @param valid 有效性标志，1表示有效，0表示无效
 */
void chat_set_wifi_valid(uint8_t valid);

/**
 * @brief 设置是否跳过第一次唤醒
 * 
 * 设置是否跳过第一次唤醒标志，用于判断是否需要跳过第一次唤醒
 * 
 * @param skip 跳过标志，1表示跳过，0表示不跳过
 */
void chat_set_skip_first_wakeup(uint8_t skip);
