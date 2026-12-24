#pragma once

#include <stdbool.h>
#include "esp_audio.h"
#include "audio_recorder.h"

#define AUDIO_PLAYER_TASK_PRIO 14
#define AUDIO_PLAYER_TASK_CORE 1

/**
 * @brief MP3播放相关的URL标记定义
 */
#define MP3_FINISH_URL_MASK "End"    // 播放结束标记
#define MP3_URL_FROM_FILE "file:/"       // 从文件系统播放的标记
#define MP3_URL_FROM_RAW "raw:/"       // 从原始数据播放的标记

/**
 * @brief 音频控制命令枚举
 */
typedef enum {
    AUDIO_CTRL_MUTE,     // 静音
    AUDIO_CTRL_UNMUTE,   // 取消静音
    AUDIO_CTRL_MAX,      // 最大枚举值
} audio_ctrl_t;

/**
 * @brief 音频输出控制回调函数类型定义
 * @param ctrl 控制命令
 */
typedef void (*audio_output_ctrl_t)(audio_ctrl_t ctrl);

/**
 * @brief 音频数据写入回调函数类型定义
 * @param data 音频数据缓冲区
 * @param len 数据长度
 */
typedef void (*audio_data_write_t)(char* data, int len);

esp_audio_handle_t audio_user_get_player(void);

void audio_player_init();

void audio_player_set_output_ctrl(audio_output_ctrl_t output_ctrl);

void audio_player_stop_speak();

// restart: 1: 停止上一次的播放
void audio_player_play_reply(const char *url, const char *tag);
void audio_player_play_url(const char* url, uint8_t restart);

int audio_player_in_running(void);

/** @brief 本地剩余待播数据量（非 0 表示还没排空）。 */
int audio_player_get_remaining_size(void);

esp_err_t audio_player_raw_mp3_write(char* buf, int len);

esp_err_t audio_player_raw_mp3_write_finish(void);

void audio_player_wait_stream_pipeline_finish(void);

void audio_player_wait_stream_pipeline_running(void);

void audio_player_raw_mp3_finish_and_restart(void);

void audio_player_stop_and_wait();

/**
 * @brief 带超时的停止并等待：不再无限等待 pipeline / 硬件。
 * @return ESP_OK 已停止；ESP_ERR_TIMEOUT 超时（调用方必须按故障处理，不能当作已停止）
 */
esp_err_t audio_player_stop_and_wait_timeout(uint32_t timeout_ms);

/**
 * @brief 当前播放代次；每次 restart=1 的播放请求都会递增，用于丢弃旧回调/旧 ACK。
 */
uint32_t audio_player_generation(void);

/**
 * @brief 输出链路是否仍在送数据（pipeline 或本地环形缓冲非空）。
 *        注意：这不等于“尾音已播完”，必须叠加硬件空闲确认。
 */
bool audio_player_output_active(void);

/**
 * @brief 记录一次强制停止请求（供上层审计 owner/代次）。
 */
uint32_t audio_player_force_stop_count(void);

void audio_player_set_upload_play_full_duplex_enable(uint8_t flag);
