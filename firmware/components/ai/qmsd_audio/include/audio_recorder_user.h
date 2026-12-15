#pragma once

#include "esp_audio.h"
#include "audio_recorder.h"

// #define VOICE_DATA_DEBUG
// #define VOICE_DATA_DEBUG_RAW

typedef enum {
    AUDIO_REC_STATUS_START,
    AUDIO_REC_STATUS_READING,
    AUDIO_REC_STATUS_END,
} audio_rec_status_t;

typedef enum {
    VAD_WAIT_VOICE = 0,
    VAD_DETECT_VOICE = 1,
} vad_detect_status_t;

typedef enum {
    AUDIO_REC_MODE_NONE,  // 无，关闭deinit所有handle
    AUDIO_REC_MODE_SR,    // 只用于语音唤醒
    AUDIO_REC_MODE_VC,    // 用于语音识别及语音通话
} audio_rec_mode_t;

typedef void (*audio_data_in_fun_t)(uint8_t* data, uint32_t len, audio_rec_status_t status);


// 开始处理音频输入，处理后有回调
void audio_recorder_read_start(uint8_t vad_detect, uint8_t rms_detect);

// 结束音频处理
void audio_recorder_read_end();

void audio_recorder_read_set_cb(audio_data_in_fun_t cb);

void audio_recorder_start_mode(audio_rec_mode_t mode);

vad_detect_status_t audio_recorder_vad_detect_status();

bool audio_recorder_get_wakeup();

