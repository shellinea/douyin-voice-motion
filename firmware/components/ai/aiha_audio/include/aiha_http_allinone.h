/**
 * @file aiha_http_allinone.h
 * @brief 语音对话系统的 HTTP 接口封装，集成了 ASR (语音识别) 和 TTS (语音合成) 功能
 */

#pragma once

#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/ringbuf.h"
#include "freertos/task.h"

#include "esp_http_client.h"
#include "aiha_http_common.h"

/** @brief 问题字符串的最大长度 */
#define AI_QUEST_STRING_SIZE 512
/** @brief 回答字符串的最大长度 */
#define AI_RSP_STRING_SIZE 1024 * 10

/** @brief 事件组句柄，用于同步 */
#define EVENT_REQUEST_NEED_EXIT BIT(1)
#define EVENT_REQUEST_EXIT_FINISH BIT(3)
#define EVENT_HANDLE_ASYNC_DESTROY BIT(4)

typedef enum {
    ALLINONE_STATUS_NOT_START = BIT(5),         /**< 系统未启动 */
    ALLINONE_STATUS_RUNNING = BIT(6),           /**< 系统运行中 */
    ALLINONE_STATUS_AUDIO_START = BIT(7),       /**< 音频采集开始 */
    ALLINONE_STATUS_AUDIO_FINISH = BIT(8),      /**< 音频采集完成 */
    ALLINONE_STATUS_ASR_VALID = BIT(9),         /**< 语音识别结果有效 */
    ALLINONE_STATUS_ASR_FINISH = BIT(10),       /**< 语音识别完成 */
    ALLINONE_STATUS_ACTION_VALID = BIT(11),     /**< 动作消息有效 */
    ALLINONE_STATUS_ANSWER_TEXT_VALID = BIT(12), /**< 回答文本有效 */
    ALLINONE_STATUS_ANSWER_MP3_VALID = BIT(13), /**< 回答 MP3 有效 */
    ALLINONE_STATUS_TTS_FINISH = BIT(14),       /**< 语音合成完成 */
    ALLINONE_STATUS_FINISH = BIT(15),           /**< 请求完成 */
    ALLINONE_STATUS_ERROR = BIT(16),            /**< 错误 */
} allinone_status_t;

typedef enum {
    ALLINONE_ERROR_CODE_NONE = 0,
    ALLINONE_ERROR_CODE_HTTP_ERROR = -1,         // 服务器出小差了，请重试
    ALLINONE_ERROR_CODE_AUDIO_WRITE_ERROR = -2,  // 服务器出小差了，请重试
    ALLINONE_ERROR_CODE_ASR_ERROR = -3,          // 没听懂你在说什么
    ALLINONE_ERROR_CODE_TTS_ERROR = -4,          // 服务器出小差了，请重试
    ALLINONE_ERROR_CODE_USER_EXIT = -5,
    ALLINONE_ERROR_CODE_MAX,
} allinone_error_code_t;

/**
 * @brief MP3 请求回调函数类型定义
 * @param url MP3 文件的 URL
 * @param new_request 是否为新请求
 * @param status 当前系统状态
 */
typedef enum {
    MP3_REQ_NEW,            // 新请求
    MP3_REQ_NEW_RAW,        // 新请求，
    MP3_REQ_RUNNING,        // 请求进行中
    MP3_REQ_FRAME_FINISH,   // 单包完成
    MP3_REQ_FINISH,         // 所有包完成
} mp3_req_status_t;

typedef void (*aiha_request_mp3_cb_t)(const char* url, uint8_t* data, uint32_t data_len, mp3_req_status_t new_request, const char *tag);

typedef bool (*aiha_request_asr_finish_cb_t)(char* asr_result, char* answer);

typedef void (*aiha_request_expression_cb_t)(char* expression);

/**
 * @brief 语音对话系统的句柄结构体
 */
typedef struct {
    esp_http_client_handle_t client;     /**< HTTP 客户端句柄 */
    EventGroupHandle_t event;            /**< 事件组句柄，用于同步 */
    RingbufHandle_t rb;                  /**< 环形缓冲区句柄，用于音频输入数据缓存 */
    char question[AI_QUEST_STRING_SIZE]; /**< 问题文本 */
    char answer[AI_RSP_STRING_SIZE];     /**< 回答文本 */
    aiha_request_mp3_cb_t mp3_cb;        /**< MP3 请求回调函数 */
    allinone_error_code_t error_code;    /**< 错误码 */
    uint8_t* chunk_data;                // 用来缓存chunk数据
    int chunk_offset;
    uint32_t chunk_size;
    uint8_t* audio_data;                // 用来缓存解析出来的base64音频
    uint32_t audio_data_len;
    uint32_t audio_data_size;

    uint8_t skip_data;
    uint32_t audio_frame_finish_offset;
    uint32_t audio_frame_finish_len;

    bool reply_has_audio;  // Actual payload or URL, not a TTS completion marker.
    uint8_t expression_mask;
    char expression[256];

    uint8_t xq_action_mask;
    uint8_t xq_action_index;
    char xq_action[256];

    uint8_t set_silent_mode_mask;
    uint8_t set_silent_mode_index;
    char set_silent_mode[256];
} aiha_allinone_handle_t;

/**
 * @brief 问答对结构体
 */
typedef struct {
    char* question;           /**< 问题文本 */
    char* answer;             /**< 回答文本 */
    allinone_status_t status; /**< 当前状态 */
} aiha_question_answer_t;

/**
 * @brief 创建语音对话系统句柄
 * @return 返回创建的句柄指针
 */
aiha_allinone_handle_t* aiha_allinone_create_handle();

/**
 * @brief 写入音频数据
 * @param handle 系统句柄
 * @param data 音频数据
 * @param len 数据长度
 * @param timeout_ms 超时时间(毫秒)
 */
void aiha_allinone_write_audio_data(aiha_allinone_handle_t* handle, const uint8_t* data, uint32_t len, uint32_t timeout_ms);

/**
 * @brief 标记音频数据写入完成
 * @param handle 系统句柄
 */
void aiha_allinone_write_audio_finish(aiha_allinone_handle_t* handle);

/**
 * @brief 等待处理完成
 * @param handle 系统句柄
 * @param timeout_ms 超时时间(毫秒)
 */
void aiha_allinone_wait_finish(aiha_allinone_handle_t* handle, uint32_t timeout_ms);

/**
 * @brief 销毁系统句柄
 * @param handle 要销毁的句柄
 */
void aiha_allinone_destroy_handle(aiha_allinone_handle_t* handle);

/**
 * @brief 设置 MP3 回调函数
 * @param cb 回调函数指针
 */
void aiha_allinone_set_mp3_cb(aiha_request_mp3_cb_t cb);

void aiha_allinone_req_init();

void aiha_allinone_req_new(uint8_t destroy_last);

void aiha_allinone_req_stop_last();

void aiha_allinone_req_write_audio_data(const uint8_t* data, uint32_t len, uint32_t timeout_ms);

void aiha_allinone_req_write_audio_finish();

void aiha_allinone_req_stop_all();

void aiha_allinone_req_stop_all_async();

allinone_status_t aiha_allinone_get_status();

allinone_error_code_t aiha_allinone_get_error_code();

void aiha_allinone_get_quest_answer(char* quest, char* answer);

void aiha_allinone_set_asr_finish_cb(aiha_request_asr_finish_cb_t cb);

void aiha_allinone_set_expression_cb(aiha_request_expression_cb_t cb);

bool aiha_allinone_req_get_expression(char* expression);

bool aiha_allinone_req_get_xq_action(char* xq_action, uint8_t* xq_action_index);

bool aiha_allinone_req_get_set_silent_mode(char* set_silent_mode, uint8_t* set_silent_mode_index);

int aiha_allinone_is_empty();
