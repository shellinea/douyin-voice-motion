#pragma once

#include "stdint.h"
#include "stdbool.h"

typedef void (*audio_hardware_command_word_detect_cb_t)(uint32_t command_word_id, uint8_t confidence);

typedef void (*audio_hardware_d1306_ota_cb_t)(bool is_ota_start);

void audio_hardware_init(void);

int audio_hardware_data_write(char *data, int len, bool sync_pcm);

int audio_hardware_data_read(char *data, int len);

void audio_hardware_set_volume(int volume);

int audio_hardware_get_volume();

void audio_hardware_add_volume(int volume);

void audio_hardware_mute(int mute);

void audio_hardware_write_reset();

int audio_hardware_get_remaining_size();

/**
 * @brief 硬件播放空闲确认：D1306 keepalive 报告 player_status=0，且已越过起播消抖窗口，
 *        同时本地播放锁未持有。仅此函数返回 true 才能作为“尾音已播完”的证据。
 */
bool audio_hardware_player_idle_confirmed(void);

/** @brief 强制停止（FORCE_STOP）累计次数，供上层判断旧代次是否已被打断。 */
uint32_t audio_hardware_get_force_stop_seq(void);

int audio_hardware_get_wakeup();

int audio_hardware_get_vad_start();

int audio_hardware_get_vad_end();

int audio_hardware_get_error();

int audio_hardware_data_write_status(uint8_t start, uint8_t stop);

int audio_hardware_get_command_word_detect();

void audio_hardware_set_command_word_detect_cb(audio_hardware_command_word_detect_cb_t cb);

void audio_hardware_lock_player();

void audio_hardware_unlock_player();

int audio_hardware_get_player_lock();

void audio_hardware_ignore_player();

void audio_hardware_unignore_player();

int audio_hardware_get_player_ignore();

uint32_t audio_hardware_get_command_word_id();

void audio_hardware_enter_wakeup();

void audio_hardware_exit_wakeup();

bool audio_hardware_in_chat();

int audio_hardware_get_d1306_ota_start();

int audio_hardware_get_d1306_ota_end();

void check_version_mismatch_flag(void);

void audio_hardware_set_d1306_ota_cb(audio_hardware_d1306_ota_cb_t cb);

void audio_hardware_write_ota_completed(void);

void audio_hardware_s3_ota_status(uint8_t flag);

void audio_hardware_factory_test_start();

bool audio_hardware_get_factory_test_result();

// 0..180 degrees, or -1 when no new angle is available.
int audio_hardware_take_doa_angle(void);
