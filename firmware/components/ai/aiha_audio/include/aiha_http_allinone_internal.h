#pragma once

#include "cJSON.h"
#include "stdint.h"
#if 0
typedef struct {
    const char* quest;
    const char* answer;
    const char* mp3_url;
    const char* img_url;
    const char* audio_data;
    uint8_t audio_finish;
    uint16_t index;
    uint8_t is_end;
    uint8_t is_asr_finish;
    int result_code;

    const char* xq_action;       // 动作名称
    uint8_t xq_action_index;     // 动作索引
} respond_data_t;
#endif
typedef struct {
    const char* quest;          /* 识别到的用户说话内容（ASR结果，问题文本） */
    const char* answer;         /* 智能体的文本回复（可能分段累计） */
    const char* mp3_url;        /* 智能体回复音频的MP3下载URL */
    const char* img_url;        /* 智能体返回的图片URL（有图文时使用） */
    const char* audio_data;     /* 智能体回复音频的Base64数据（直接内嵌传输的音频片段） */
    uint8_t audio_finish;       /* 本次audio_data是否是音频帧的结尾标记（1表示此帧结束） */
    uint16_t index;             /* 当前片段的序号（用于顺序处理/调试） */
    uint8_t is_tts_start;       /* TTS是否开始（true表示TTS开始） */
    uint8_t is_tts_finish;      /* 会话或本轮TTS是否结束（true表示TTS结束） */
    uint8_t is_asr_finish;      /* 语音识别是否结束（true表示ASR结束） */
    int result_code;            /* 结果码（0为成功，非0为错误，需根据上层逻辑处理） */

    const char* xq_action;       // 动作名称
    uint8_t xq_action_index;     // 动作索引

    const char* set_silent_mode; // 静默模式名称
    uint8_t set_silent_mode_index; // 静默模式索引  0: 关闭静默模式 1: 开启静默模式
} respond_data_t;

cJSON* aiha_http_allinone_deal_chunk(const char* data, uint16_t data_len, respond_data_t* rsp);

void sanitize_answer(const char* answer, char* answer_dst);
