#include "cJSON.h"
#include "esp_err.h"
#include "esp_log.h"

#include "aiha_audio_http.h"
#include "aiha_http_allinone.h"
#include "aiha_http_allinone_internal.h"
#include "aiha_http_common.h"
#include "string.h"

#define TAG "aiha.allinOne"

static cJSON* parse_respond_json(const char* json_string, respond_data_t* rsp);
/* 消息类型: 统一字段: resultCode */
typedef enum {
    MSG_ASR,        /* ASR(云端语音转文字) 包含字段: asrFinish, asrResult, index ,resultCode*/
    MSG_FUNCTION,   /* 功能 包含字段: finish, func, index ,param ,resultCode  param: action: 动作索引 */
    MSG_TEXT,       /* 文本 包含字段: content, finish, index, url ,resultCode*/
    MSG_TTS_CTRL,   /* TTS控制 包含字段: ttsStart, ttsFinish, index ,resultCode*/
    MSG_AUDIO,      /* 音频 包含字段: audioData, audioFinish, finish, index ,resultCode*/
    MSG_DONE,       /* 完成 包含字段: finish, index ,resultCode*/
    MSG_UNKNOWN     /* 未知 */
} msg_type_t;

static msg_type_t classify_msg(cJSON* root) {
    if (cJSON_HasObjectItem(root, "asrFinish")) 
        return MSG_ASR;
    if (cJSON_HasObjectItem(root, "func")) 
        return MSG_FUNCTION;
    if (cJSON_HasObjectItem(root, "audioData")) 
        return MSG_AUDIO;
    if (cJSON_HasObjectItem(root, "ttsStart") || cJSON_HasObjectItem(root, "ttsFinish")) 
        return MSG_TTS_CTRL;
    if (cJSON_HasObjectItem(root, "content")) 
        return MSG_TEXT;
    if (cJSON_HasObjectItem(root, "finish")) 
        return MSG_DONE;
    return MSG_UNKNOWN;
}
#if 0 // 旧逻辑
/* 解析响应JSON */
static cJSON* parse_respond_json(const char* json_string, respond_data_t* rsp) {
    // 解析JSON字符串
    cJSON* json = cJSON_Parse(json_string);
    if (json == NULL) {
        ESP_LOGE(TAG, "Error before: %s", cJSON_GetErrorPtr());
        return NULL;
    }
    
    char *printed_json = cJSON_Print(json);              // 可读性好，带缩进
    if (printed_json != NULL) {
        ESP_LOGI(TAG, "json: %s", printed_json);
        free(printed_json);       // ✅ 重要：一定要 free，不然会内存泄漏
    }

    /* 提取audioData字段 -- 音频数据 */
    cJSON* audio_data = cJSON_GetObjectItemCaseSensitive(json, "audioData");
    if (cJSON_IsString(audio_data)) {
        rsp->audio_data = audio_data->valuestring;
    }

    /* 提取audioFinish字段 -- 音频结束 */
    cJSON* audio_finish = cJSON_GetObjectItemCaseSensitive(json, "audioFinish");
    if (audio_finish) {
        rsp->audio_finish = cJSON_IsTrue(audio_finish);
    }
    
    /* 提取resultCode字段 -- 结果码 */
    cJSON* result_code = cJSON_GetObjectItemCaseSensitive(json, "resultCode");
    if (result_code != NULL && cJSON_IsNumber(result_code) && result_code->valueint != 0) {
        cJSON* result_msg = cJSON_GetObjectItemCaseSensitive(json, "resultMsg");
        if (result_msg != NULL && cJSON_IsString(result_msg)) {
            rsp->answer = result_msg->valuestring;
        } else {
            rsp->answer = "未知错误";
        }
        ESP_LOGE(TAG, "Req failed: resultCode: %d - %s", result_code->valueint, rsp->answer);
        return json;
    }

    /* 提取asrFinish字段 -- 语音识别结束 */
    cJSON* asr_finish = cJSON_GetObjectItemCaseSensitive(json, "asrFinish");
    if (asr_finish) {
        rsp->is_asr_finish = cJSON_IsTrue(asr_finish);
    }

    /* 提取asrResult字段 -- 语音识别结果 */
    cJSON* asr_result = cJSON_GetObjectItemCaseSensitive(json, "asrResult");
    if (asr_result) {
        ESP_LOGD(TAG, "ASR Result: %s", asr_result->valuestring);
        rsp->quest = asr_result->valuestring;
        return json;
    }

    /* 提取func字段 -- 功能 */
    cJSON* func = cJSON_GetObjectItemCaseSensitive(json, "func");
    if (cJSON_IsString(func)) {
        ESP_LOGI(TAG, "func: %s", func->valuestring);
        if (strcmp(func->valuestring, "xq_action") == 0) {
            /* 提取param字段 */
            cJSON* param = cJSON_GetObjectItemCaseSensitive(json, "param");
            if (cJSON_IsObject(param)) {
                cJSON* action_id = cJSON_GetObjectItemCaseSensitive(param, "action");
                if (cJSON_IsNumber(action_id)) {
                    rsp->xq_action_index = action_id->valueint;
                    rsp->xq_action = func->valuestring;
                }
            }
        }
    }

    /* 提取content字段 -- 回答内容 */
    cJSON* content = cJSON_GetObjectItemCaseSensitive(json, "content");
    if (!cJSON_IsString(content) || (content->valuestring == NULL)) {
        ESP_LOGE(TAG, "ESP_FAILED: content not found or not a string");
        return json;
    }
    ESP_LOGD(TAG, "content: %s", content->valuestring);
    rsp->answer = content->valuestring;

    /* 提取finish字段 -- 请求结束 */
    cJSON* finish = cJSON_GetObjectItemCaseSensitive(json, "finish");
    if (!cJSON_IsBool(finish)) {
        ESP_LOGE(TAG, "ESP_FAILED: finish not found or not a boolean");
        return json;
    }
    rsp->is_tts_finish = cJSON_IsTrue(finish);
    ESP_LOGD(TAG, "finish: %s", cJSON_IsTrue(finish) ? "true" : "false");

    
    /* 提取index字段 -- 索引 */
    cJSON* index = cJSON_GetObjectItemCaseSensitive(json, "index");
    if (!cJSON_IsNumber(index)) {
        ESP_LOGE(TAG, "ESP_FAILED: index not found or not a number");
        return json;
    }
    ESP_LOGD(TAG, "index: %d", index->valueint);
    rsp->index = index->valueint;

    /* 提取url字段 -- 音频URL */
    cJSON* url = cJSON_GetObjectItemCaseSensitive(json, "url");
    if (!cJSON_IsString(url) || (url->valuestring == NULL)) {
        ESP_LOGE(TAG, "ESP_FAILED: url not found or not a string");
        // 仍然返回 json，但设置错误标志
        rsp->result_code = -1;
        return json;
    }
    ESP_LOGD(TAG, "url: %s", url->valuestring);
    rsp->mp3_url = url->valuestring;

    return json;
}
#endif

/* 解析响应JSON */
static cJSON* parse_respond_json(const char* json_string, respond_data_t* rsp) {
    // 解析JSON字符串
    cJSON* json = cJSON_Parse(json_string);
    if (json == NULL) {
        ESP_LOGE(TAG, "Error before: %s", cJSON_GetErrorPtr());
        return NULL;
    }
    
    // char *printed_json = cJSON_Print(json);              // 可读性好，带缩进
    // if (printed_json != NULL) {
    //     ESP_LOGI(TAG, "json: %s", printed_json);
    //     free(printed_json);       // ✅ 重要：一定要 free，不然会内存泄漏
    // }

    // 通用：resultCode 非 0 直接上抛（与原逻辑一致）
    cJSON* result_code = cJSON_GetObjectItemCaseSensitive(json, "resultCode");
    if (result_code && cJSON_IsNumber(result_code) && result_code->valueint != 0) {
        cJSON* result_msg = cJSON_GetObjectItemCaseSensitive(json, "resultMsg");
        if (result_msg != NULL && cJSON_IsString(result_msg)) {
            rsp->answer = result_msg->valuestring;
        } else {
            rsp->answer = "未知错误";
        }
        rsp->result_code = result_code->valueint;
        ESP_LOGE(TAG, "Req failed: resultCode: %d - %s", rsp->result_code, rsp->answer);
        return json;
    }
    rsp->result_code = 0;
    // 分类处理
    msg_type_t allinone_respond_type = classify_msg(json);
    switch (allinone_respond_type) {
        case MSG_ASR: { /* ASR(云端语音转文字): asrFinish, asrResult, index ,resultCode */
            cJSON* asr_finish = cJSON_GetObjectItemCaseSensitive(json, "asrFinish");
            if (asr_finish != NULL && cJSON_IsBool(asr_finish)) { 
                rsp->is_asr_finish = cJSON_IsTrue(asr_finish);
                ESP_LOGD(TAG, "ASR Finish: %s", rsp->is_asr_finish ? "true" : "false");
            }
            cJSON* asr_result = cJSON_GetObjectItemCaseSensitive(json, "asrResult");
            if (asr_result != NULL && cJSON_IsString(asr_result)) {
                rsp->quest = asr_result->valuestring;
                ESP_LOGD(TAG, LOG_COLOR(LOG_COLOR_BLUE) "ASR Result: %s" LOG_RESET_COLOR, rsp->quest);
            }
            // index 可选
            cJSON* index = cJSON_GetObjectItemCaseSensitive(json, "index");
            if (index != NULL && cJSON_IsNumber(index)) {
                rsp->index = index->valueint;
                ESP_LOGD(TAG, "index: %d", rsp->index);
            }
            break;
        }
        case MSG_FUNCTION: { /* 功能: finish, func, index ,param ,resultCode  param: action: 动作索引 */
            cJSON* func = cJSON_GetObjectItemCaseSensitive(json, "func");
            if (func != NULL && cJSON_IsString(func)) {
                ESP_LOGI(TAG, "func: %s", func->valuestring);
                if (strcmp(func->valuestring, "xq_action") == 0) {
                    /* 提取param字段 */
                    cJSON* param = cJSON_GetObjectItemCaseSensitive(json, "param");
                    if (cJSON_IsObject(param)) {
                        cJSON* action_id = cJSON_GetObjectItemCaseSensitive(param, "action");
                        if (cJSON_IsNumber(action_id)) {
                            rsp->xq_action_index = action_id->valueint;
                            rsp->xq_action = func->valuestring;
                        }
                    }
                } else if (strcmp(func->valuestring, "set_silent_mode") == 0) {
                    ESP_LOGI(TAG, "func->valuestring: %s", func->valuestring);
                    /* 提取param字段 */
                    cJSON* param = cJSON_GetObjectItemCaseSensitive(json, "param");
                    if (cJSON_IsObject(param)) {
                        cJSON* action = cJSON_GetObjectItemCaseSensitive(param, "action");
                        if (cJSON_IsNumber(action)) {
                            rsp->set_silent_mode_index = action->valueint;
                            rsp->set_silent_mode = func->valuestring;
                            ESP_LOGW(TAG, "set_silent_mode_index: %d", rsp->set_silent_mode_index);
                        }
                    }
                }
            }
            break;
        }
        case MSG_TEXT: { /* 回复文本消息: content, finish, index, url ,resultCode */
            cJSON* content = cJSON_GetObjectItemCaseSensitive(json, "content");  // 可为空串
            if (content != NULL && cJSON_IsString(content)) {
                rsp->answer = content->valuestring;
                ESP_LOGD(TAG, "content: %s", rsp->answer);
            }
            cJSON* finish = cJSON_GetObjectItemCaseSensitive(json, "finish");
            if (finish != NULL && cJSON_IsBool(finish)) {
                rsp->is_tts_finish = cJSON_IsTrue(finish);
                ESP_LOGD(TAG, "finish: %s", rsp->is_tts_finish ? "true" : "false");
            }
            cJSON* index = cJSON_GetObjectItemCaseSensitive(json, "index");
            if (index != NULL && cJSON_IsNumber(index)) {
                rsp->index = index->valueint;
                ESP_LOGD(TAG, "index: %d", rsp->index);
            }
            cJSON* url = cJSON_GetObjectItemCaseSensitive(json, "url");
            if (url != NULL && cJSON_IsString(url)) {
                rsp->mp3_url = url->valuestring;
                ESP_LOGD(TAG, "url: %s", rsp->mp3_url);
            }
            break;
        }
        case MSG_TTS_CTRL: {    /* TTS控制: ttsStart/ttsFinish, index ,resultCode */
            cJSON* tts_start = cJSON_GetObjectItemCaseSensitive(json, "ttsStart");
            if (tts_start != NULL && cJSON_IsBool(tts_start)) {
                ESP_LOGD(TAG, "TTS start: %s", cJSON_IsTrue(tts_start) ? "true" : "false");
                rsp->is_tts_start = cJSON_IsTrue(tts_start);
            }
            cJSON* tts_finish = cJSON_GetObjectItemCaseSensitive(json, "ttsFinish");
            if (tts_finish != NULL && cJSON_IsBool(tts_finish)) {
                ESP_LOGD(TAG, "TTS finish: %s", cJSON_IsTrue(tts_finish) ? "true" : "false");
                rsp->is_tts_finish = cJSON_IsTrue(tts_finish);
            }
            break;
        }
        case MSG_AUDIO: {   /* 音频: audioData, audioFinish, finish, index ,resultCode , url */
            cJSON* audio_data = cJSON_GetObjectItemCaseSensitive(json, "audioData");
            if (audio_data != NULL && cJSON_IsString(audio_data)) {
                extern int audio_hardware_get_player_ignore();
                if(audio_hardware_get_player_ignore() == 0) /* 不忽略音频 */
                {
                    rsp->audio_data = audio_data->valuestring;
                    ESP_LOGD(TAG, "audioData: %s", rsp->audio_data);
                }
            }
            cJSON* audio_finish = cJSON_GetObjectItemCaseSensitive(json, "audioFinish");
            if (audio_finish != NULL && cJSON_IsBool(audio_finish)) {
                rsp->audio_finish = cJSON_IsTrue(audio_finish);
                ESP_LOGD(TAG, "audioFinish: %s", cJSON_IsTrue(audio_finish) ? "true" : "false");
            }
            cJSON* finish = cJSON_GetObjectItemCaseSensitive(json, "finish");
            if (finish != NULL && cJSON_IsBool(finish)) {
                rsp->is_tts_finish = cJSON_IsTrue(finish);
                ESP_LOGD(TAG, "finish: %s", rsp->is_tts_finish ? "true" : "false");
            }
            cJSON* index = cJSON_GetObjectItemCaseSensitive(json, "index");
            if (index != NULL && cJSON_IsNumber(index)) {
                rsp->index = index->valueint;
                ESP_LOGD(TAG, "index: %d", rsp->index);
            }
            break;
        }
        case MSG_DONE: {    /* 完成: finish, index ,resultCode */
            cJSON* finish = cJSON_GetObjectItemCaseSensitive(json, "finish");
            if (finish != NULL && cJSON_IsBool(finish)) {
                rsp->is_tts_finish = cJSON_IsTrue(finish);
                ESP_LOGD(TAG, "finish: %s", rsp->is_tts_finish ? "true" : "false");
            }
            cJSON* index = cJSON_GetObjectItemCaseSensitive(json, "index");
            if (index != NULL && cJSON_IsNumber(index)) {
                rsp->index = index->valueint;
                ESP_LOGD(TAG, "index: %d", rsp->index);
            }
            break;
        }
        case MSG_UNKNOWN:
        default:
            ESP_LOGW(TAG, "Unknown message shape, keys may be optional for this frame");
            // 尝试“宽松回退”：不强制任何必选字段，防止误判
            // 你也可以在此根据线上实际再补规则
            break;
    }
    // url/index 在多数帧里都不是必选 → 仅调试提示，不当作错误
    if (!cJSON_HasObjectItem(json, "index")) {
        ESP_LOGD(TAG, "index missing (ok in some frames)");
    }
    if (!cJSON_HasObjectItem(json, "url")) {
        ESP_LOGD(TAG, "url missing (ok in non-audio-url frames)");
    }
    return json;
}



cJSON* aiha_http_allinone_deal_chunk(const char* data, uint16_t data_len, respond_data_t* rsp) {
    if (data_len < 3) {
        ESP_LOGD(TAG, "Invalid chunk data: %.*s", data_len, data);
        return NULL;
    }

    if (strncmp(data, "data:", 5) == 0) {
        data_len -= 5;
        data += 5;
    }

    if (data[0] != '{') {
        // 查询data是不是data:开头
        ESP_LOGD(TAG, "Invalid chunk data: %.*s", data_len, data);
        return NULL;
    }

    cJSON* json = parse_respond_json(data, rsp);
    if (json == NULL) {
        return NULL;
    }

    return json;
}

// 去除字符串中的**和\n\n
void sanitize_answer(const char* answer, char* answer_dst) {
    const char* src = answer;
    char* dst = answer_dst;
    while (*src) {
        if (*src == '*' && *(src + 1) == '*') {
            src += 2;
        } else if (*src == '\n' && *(src + 1) == '\n') {
            src += 1;
        } else {
            *dst++ = *src++;
        }
    }
    *dst = '\0';
}


