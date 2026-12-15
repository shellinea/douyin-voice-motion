#include "esp_log.h"
#include "aiha_http_common.h"
#include "aiha_audio_http.h"

#define TAG "aiha.tts"

#define AI_TTS_URL "http://%s.llm.aiha.cloud:8099/dsse/tts/url_ret/"

static aiha_tts_cb_t g_tts_cb = NULL;

typedef struct {
    aiha_tts_cb_t cb;
    void* user_data;
} tts_user_data_t;

static esp_err_t http_request_tts_cb(esp_http_client_event_t* evt) {
    ESP_LOGD(TAG, "HTTP event %d", evt->event_id);
    if (evt->event_id == HTTP_EVENT_ON_HEADER) {
        if (strcmp(evt->header_key, "Date") == 0) {
            http_sync_time_from_event(evt);
        }
    } else if (evt->event_id == HTTP_EVENT_ON_DATA) {
        ESP_LOGD(TAG, "HTTP_EVENT_ON_DATA %d: %.*s", evt->data_len, evt->data_len, (char*)evt->data);
        char* data = (char*)evt->data;
        data[evt->data_len] = '\0';

        const char* key = "\"data\":\"";
        char* start = strstr(data, key);

        if (start) {
            start += strlen(key);           // 移动指针到值的开始位置
            char* end = strchr(start, '"'); // 找到结束引号的位置

            if (end) {
                tts_user_data_t *user_data = (tts_user_data_t*)evt->user_data;
                if (user_data && user_data->cb) {
                    *end = '\0';
                    user_data->cb(start, user_data->user_data);
                }
            } else {
                // 找不到结束引号
                ESP_LOGE(TAG, "end quote not found.");
            }
        } else {
            // 没有找到 key 的情况
            ESP_LOGD(TAG, "Key not found in JSON.");
        }
    }
    return ESP_OK;
}

void aiha_request_tts(const char* text, void* user_data) {
    char aiha_tts_url[80];
    snprintf(aiha_tts_url, 80, AI_TTS_URL "%s", aiha_get_production_id(), aiha_get_device_id());

    ESP_LOGD(TAG, "request tts: %s", aiha_tts_url);
    static tts_user_data_t tts_user_data = {0};
    tts_user_data.cb = g_tts_cb;
    tts_user_data.user_data = user_data;
    esp_http_client_config_t config = {
        .url = aiha_tts_url,
        .method = HTTP_METHOD_POST,
        .user_agent = "CATEYES",
        .timeout_ms = 2000,
        .event_handler = http_request_tts_cb,
        .user_data = &tts_user_data,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        goto exit;
    }

    esp_http_client_set_method(client, HTTP_METHOD_POST);
    esp_http_client_set_header(client, "Connection", "keep-alive");
    esp_http_client_set_header(client, "Content-Type", "text/plain");
    aiha_request_add_sign(client);
    esp_http_client_set_post_field(client, text, strlen(text));
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK && esp_http_client_get_status_code(client) == 200) {
        ESP_LOGI(TAG, "HTTP request tts success");
    } else {
        ESP_LOGE(TAG, "HTTP request tts failed: %s", esp_err_to_name(err));
        err = ESP_FAIL;
    }

exit:
    if (client) {
        esp_http_client_cleanup(client);
    }
}

void aiha_request_tts_set_cb(aiha_tts_cb_t cb) {
    g_tts_cb = cb;
}
