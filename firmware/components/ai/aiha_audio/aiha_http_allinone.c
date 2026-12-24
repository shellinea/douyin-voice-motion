#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/ringbuf.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "aiha_audio_http.h"
#include "aiha_http_allinone.h"
#include <string.h>
#include "aiha_http_allinone_internal.h"
#include "aiha_http_common.h"
#include "qmsd_utils.h"

#include "mbedtls/base64.h"
#include <stdbool.h>

#define TAG "aiha.allinOne"

// #define AI_ALLINONE_CHUNK_URL "http://%s.llm.aiha.cloud:8099/dsse/llm_allInOne/v3/aac?convertMp3=true&format=aac&needText=true"
#define AI_ALLINONE_CHUNK_URL "http://%s.llm.aiha.cloud:8099/dsse/llm_allInOne/v4/aac?convertMp3=true&format=aac&needText=true&directlyAudioData=true"

#ifdef CONFIG_SPIRAM
#define AI_ALLINONE_RB_SIZE (50 * 1024)
#else
#define AI_ALLINONE_RB_SIZE (5 * 1024)
#endif

#define AI_ALLINONE_CHUNK_AUDIO_SIZE (5 * 1024 + 10)
#define AI_CHUNK_STASH_SIZE (12 * 1024)
#define AI_ALLINONE_FRAME_LEN (4 * 1024)

static aiha_allinone_handle_t* aiha_allinone_handle_current = NULL;
static aiha_allinone_handle_t* aiha_allinone_handle_last = NULL;
static SemaphoreHandle_t aiha_allinone_semaphore = NULL;
static aiha_request_mp3_cb_t g_mp3_cb = NULL;
static aiha_request_asr_finish_cb_t g_asr_finish_cb = NULL;
static aiha_request_expression_cb_t g_expression_cb = NULL;

static esp_err_t write_chunk_manual(esp_http_client_handle_t client, const uint8_t* data, size_t len) {
    // 1. 写入chunk大小
    char chunk_header[32];
    int header_len = snprintf(chunk_header, sizeof(chunk_header), "%X\r\n", len);
    if (esp_http_client_write(client, chunk_header, header_len) <= 0) {
        return ESP_FAIL;
    }

    // 2. 写入数据
    if (len > 0) {
        if (esp_http_client_write(client, (const char*)data, len) <= 0) {
            return ESP_FAIL;
        }
    }

    // 3. 写入chunk结尾
    if (esp_http_client_write(client, "\r\n", 2) <= 0) {
        return ESP_FAIL;
    }

    return ESP_OK;
}

// Keep an incomplete leading tag (including '<') private until '>' arrives.
// expression_mask remains zero, so audio never sees a partial tag.
static bool capture_expression(char *name, size_t capacity, const char *chunk)
{
    const char *p = chunk + strspn(chunk, " \t\r\n");
    size_t n = strlen(name);
    if (*p == '<') n = 0;
    else if (!n) return false;
    else p = chunk;
    while (*p && *p != '>') {
        if (n + 1 >= capacity || (n && *p == '<')) {
            name[0] = 0;
            return false;
        }
        name[n++] = *p++;
    }
    name[n] = 0;
    if (!*p) return false;
    memmove(name, name + 1, n);
    return n > 1;
}

static void aiha_http_allinone_update_with_rsp(aiha_allinone_handle_t* handle, respond_data_t* rsp) {

    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (xEventGroupGetBits(handle->event) & EVENT_REQUEST_NEED_EXIT) {
        xSemaphoreGive(aiha_allinone_semaphore);
        return;
    }
    if (rsp->quest && rsp->quest[0] != '\0') {
        strncpy(handle->question, rsp->quest, AI_QUEST_STRING_SIZE - 2);
        ESP_LOGD(TAG, "question: %s", handle->question);
        xEventGroupSetBits(handle->event, ALLINONE_STATUS_ASR_VALID);
    }
    /* 提取xq_action字段，并设置xq_action_mask */
    if (rsp->xq_action && rsp->xq_action[0] != '\0') {
        strncpy(handle->xq_action, rsp->xq_action, sizeof(handle->xq_action));
        handle->xq_action_index = rsp->xq_action_index;
        ESP_LOGD(TAG, "xq_action: %s", handle->xq_action);
        if (handle->xq_action_mask == 0) {
            handle->xq_action_mask = 1;
        }
        xEventGroupSetBits(handle->event, ALLINONE_STATUS_ACTION_VALID);
    }else if (rsp->set_silent_mode && rsp->set_silent_mode[0] != '\0') {
        strncpy(handle->set_silent_mode, rsp->set_silent_mode, sizeof(handle->set_silent_mode));
        handle->set_silent_mode_index = rsp->set_silent_mode_index;
        ESP_LOGD(TAG, "set_silent_mode: %s", handle->set_silent_mode);
        if (handle->set_silent_mode_mask == 0) {
            handle->set_silent_mode_mask = 1;
        }
        xEventGroupSetBits(handle->event, ALLINONE_STATUS_ACTION_VALID);
    }

    if (rsp->answer && rsp->answer[0] != '\0') {
        if (AI_RSP_STRING_SIZE > 256) {
            uint32_t answer_len = strlen(handle->answer);
            uint32_t rsp_len = strlen(rsp->answer);
            if (answer_len + rsp_len < sizeof(handle->answer)) {
                if (!handle->expression_mask &&
                    capture_expression(handle->expression, sizeof(handle->expression), rsp->answer)) {
                    handle->expression_mask = 1;
                    if (g_expression_cb) g_expression_cb(handle->expression);
                    ESP_LOGI(TAG, "expression: %s", handle->expression);
                }

                strncat(handle->answer, rsp->answer, AI_RSP_STRING_SIZE - 2);
                uint32_t offset = answer_len > 2 ? answer_len - 2 : 0;
                sanitize_answer(handle->answer + offset, handle->answer + offset);
                ESP_LOGD(TAG, "answer: %s", handle->answer);
            }
        }
        xEventGroupSetBits(handle->event, ALLINONE_STATUS_ANSWER_TEXT_VALID);
    }

    if (rsp->audio_data && rsp->audio_data[0]) {
        uint8_t new_request = (xEventGroupGetBits(handle->event) & ALLINONE_STATUS_ANSWER_MP3_VALID) ? 0 : 1;
        xEventGroupSetBits(handle->event, ALLINONE_STATUS_ANSWER_MP3_VALID);
        if (handle->mp3_cb != NULL && new_request) {
            handle->mp3_cb(NULL, NULL, 0, MP3_REQ_NEW_RAW, handle->expression_mask == 1 ? handle->expression : NULL);
        }
        size_t olen = 0;
        mbedtls_base64_decode(handle->audio_data + handle->audio_data_len,
                              handle->audio_data_size - handle->audio_data_len,
                              &olen,
                              (unsigned char*)rsp->audio_data,
                              strlen(rsp->audio_data));
        if (rsp->audio_finish) {    /* 音频结束 */
            handle->audio_frame_finish_offset = handle->audio_data_len;
            handle->audio_frame_finish_len = olen;
        }
        if (olen) handle->reply_has_audio = true;
        handle->audio_data_len += olen;
        ESP_LOGD(TAG, "audio_data_len: %" PRIu32, handle->audio_data_len);
    }

    if (rsp->mp3_url && rsp->mp3_url[0] != '\0') {
        uint8_t new_request = (xEventGroupGetBits(handle->event) & ALLINONE_STATUS_ANSWER_MP3_VALID) ? 0 : 1;
        xEventGroupSetBits(handle->event, ALLINONE_STATUS_ANSWER_MP3_VALID);
        if (handle->mp3_cb != NULL) {
            handle->reply_has_audio = true;
            handle->mp3_cb(rsp->mp3_url, NULL, 0, new_request ? MP3_REQ_NEW : MP3_REQ_RUNNING, handle->expression_mask == 1 ? handle->expression : NULL);
        }
    }

    if (rsp->is_asr_finish) {
        xEventGroupSetBits(handle->event, ALLINONE_STATUS_ASR_FINISH);
    }
    if (rsp->is_tts_finish) {
        xEventGroupSetBits(handle->event, ALLINONE_STATUS_TTS_FINISH);
    }
    if (rsp->result_code != 0) {
        xEventGroupSetBits(handle->event, ALLINONE_STATUS_ERROR);
    }

    xSemaphoreGive(aiha_allinone_semaphore);
}

static esp_err_t http_post_allinone_cb(esp_http_client_event_t* evt) {
    aiha_allinone_handle_t* handle = (aiha_allinone_handle_t*)evt->user_data;

    if (evt->event_id == HTTP_EVENT_ON_HEADER) {
        http_sync_time_from_event(evt);
    } else if (evt->event_id == HTTP_EVENT_ON_DATA) {
        if (evt->data_len == 0 || handle->skip_data) {
            return ESP_OK;
        }
        if (!esp_http_client_is_chunked_response(evt->client)) {
            ESP_LOGE(TAG, "Not chunk data");
            return ESP_FAIL;
        }

        int chunk_len = 0;
        esp_http_client_get_chunk_length(evt->client, &chunk_len);

        uint32_t data_offset = 0;
        int data_len = evt->data_len;
        char* evt_data = (char*)evt->data;

        while (data_offset < data_len) {
            char data_now = evt_data[data_offset];
            handle->chunk_data[handle->chunk_offset] = data_now;
            if (data_now == '\n' && handle->chunk_offset > 0 &&
                (handle->chunk_data[handle->chunk_offset - 1] == '\n' || handle->chunk_data[handle->chunk_offset - 1] == '\r')) {
                handle->chunk_data[handle->chunk_offset + 1] = '\0';
                ESP_LOGD(TAG, "HTTP_EVENT_ON_DATA %d: %.*s", handle->chunk_offset, handle->chunk_offset, (char*)handle->chunk_data);

                respond_data_t rsp;
                memset(&rsp, 0, sizeof(rsp));
                cJSON* json = aiha_http_allinone_deal_chunk((char*)handle->chunk_data, handle->chunk_offset + 1, &rsp);
                if (json) {
                    aiha_http_allinone_update_with_rsp(handle, &rsp);
                    cJSON_Delete(json);
                }

                handle->chunk_offset = 0;
            } else {
                handle->chunk_offset += 1;
            }
            data_offset += 1;
        }
        return ESP_OK;
    }
    return ESP_OK;
}

static void aiha_request_task(void* arg) {
    int8_t asr_finish = 0;
    int8_t retry_count_available = 3;
    aiha_allinone_handle_t* handle = (aiha_allinone_handle_t*)arg;
    char aiha_allinone_url[256];
    snprintf(aiha_allinone_url, 256, AI_ALLINONE_CHUNK_URL, aiha_get_production_id());

    handle->audio_data_size = AI_ALLINONE_CHUNK_AUDIO_SIZE;
    handle->audio_data = (uint8_t*)qmsd_malloc(handle->audio_data_size);
    handle->audio_data_len = 0;
    handle->audio_frame_finish_len = 0;
    handle->skip_data = 0;

retry:
    esp_http_client_config_t config = {
        .url = aiha_allinone_url,
        .event_handler = http_post_allinone_cb,
        .method = HTTP_METHOD_POST,
        .user_agent = "CATEYES",
        .user_data = handle,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    handle->client = client;
    if (client == NULL) {
        ESP_LOGE(TAG, "Failed to initialize HTTP client");
        handle->error_code = ALLINONE_ERROR_CODE_HTTP_ERROR;
        handle->client = NULL; // 明确设置为NULL
        goto exit;
    }

    // 设置为chunked传输
    aiha_request_add_sign(client);
    esp_http_client_set_header(client, "Transfer-Encoding", "chunked");
    esp_http_client_set_header(client, "Content-Type", "application/octet-stream");
    ESP_LOGI(TAG, "open http client");
    esp_http_client_set_timeout_ms(client, 1000);

    // 开始分块传输
    esp_err_t err = esp_http_client_open(client, -1);  // -1表示使用chunked传输
    if (err != ESP_OK) {
        if (xEventGroupGetBits(handle->event) & EVENT_REQUEST_NEED_EXIT) {
            retry_count_available = 0;
        }
        retry_count_available -= 1;
        ESP_LOGE(TAG, "Failed to open HTTP connection: %s, retry: %d", esp_err_to_name(err), retry_count_available);
        if (retry_count_available > 0) {
            // 先彻底关闭和清理
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            handle->client = NULL;
            goto retry;
        }
        handle->error_code = ALLINONE_ERROR_CODE_HTTP_ERROR;
        goto exit;
    }

    esp_http_client_set_timeout_ms(client, 3000);
    while (1) {
        size_t item_size = 0;
        uint8_t* data = (uint8_t*)xRingbufferReceive(handle->rb, &item_size, pdMS_TO_TICKS(10));
        EventBits_t event_bits = xEventGroupGetBits(handle->event);

        if (event_bits & EVENT_REQUEST_NEED_EXIT) {
            goto exit;
        }
        if (data == NULL || item_size == 0) {
            if (event_bits & ALLINONE_STATUS_AUDIO_FINISH) {
                break;
            }
            continue;
        }
        if (write_chunk_manual(client, data, item_size) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to write data chunk");
            handle->error_code = ALLINONE_ERROR_CODE_AUDIO_WRITE_ERROR;
            goto exit;
        }
        // ESP_LOGI(TAG, "write_chunk_manual %d", item_size);
        if (!(event_bits & ALLINONE_STATUS_AUDIO_START)) {
            xEventGroupSetBits(handle->event, ALLINONE_STATUS_AUDIO_START);
        }
        vRingbufferReturnItem(handle->rb, data);
    }

    write_chunk_manual(client, NULL, 0);
    ESP_LOGI(TAG, "write_chunk_manual end");

    // 拉取回复响应头
    int content_length = esp_http_client_fetch_headers(client);
    if (content_length != 0) {
        ESP_LOGE(TAG, "HTTP client fetch headers failed, retry: %d", retry_count_available);
        handle->error_code = ALLINONE_ERROR_CODE_HTTP_ERROR;
        goto exit;
    }

    ESP_LOGI(TAG, "content_length: %d", content_length);
    esp_http_client_set_timeout_ms(client, 20000);

    aiha_request_mp3_cb_t mp3_cb = NULL;

    while (!esp_http_client_is_complete_data_received(client)) {
        int data_read = esp_http_client_get_data(client);
        EventBits_t event_bits = xEventGroupGetBits(handle->event);
        if (event_bits & EVENT_REQUEST_NEED_EXIT) {
            goto exit;
        }
        // The transport returns zero after the configured read timeout. A
        // complete zero-byte read may already have processed the final frame.
        if (data_read < 0 || (data_read == 0 && !esp_http_client_is_complete_data_received(client))) {
            if (data_read == 0) ESP_LOGE(TAG, "AIHA response read timed out before completion");
            handle->error_code = ALLINONE_ERROR_CODE_HTTP_ERROR;
            goto exit;
        }

        if (event_bits & ALLINONE_STATUS_ASR_FINISH && !asr_finish) {
            asr_finish = 1;
            if (g_asr_finish_cb) {
                bool edit_answer = g_asr_finish_cb(handle->question, handle->answer);
                if (edit_answer) {
                    xEventGroupSetBits(handle->event, ALLINONE_STATUS_ANSWER_TEXT_VALID | ALLINONE_STATUS_ANSWER_MP3_VALID);
                    handle->reply_has_audio = true;
                    aiha_request_tts(handle->answer, NULL);
                    goto exit;
                }
            }
        }

        if (handle->audio_data_len) {
            // ESP_LOGI(TAG, "Starting HTTP request...");
            if (handle->audio_frame_finish_len) {
                if (handle->audio_frame_finish_offset) {
                    mp3_cb = handle->mp3_cb;
                    if (mp3_cb) {
                        mp3_cb(NULL, handle->audio_data, handle->audio_data_len, MP3_REQ_RUNNING, NULL);
                    }
                    mp3_cb = handle->mp3_cb;
                    if (mp3_cb) {
                        mp3_cb(NULL, NULL, 0, MP3_REQ_FRAME_FINISH, NULL);
                    }
                } else {
                    mp3_cb = handle->mp3_cb;
                    if (mp3_cb) {
                        mp3_cb(NULL, handle->audio_data, handle->audio_frame_finish_len, MP3_REQ_RUNNING, NULL);
                    }
                    mp3_cb = handle->mp3_cb;
                    if (mp3_cb) {
                        mp3_cb(NULL, NULL, 0, MP3_REQ_FRAME_FINISH, NULL);
                    }
                    handle->audio_data_len = handle->audio_data_len - handle->audio_frame_finish_len;
                    mp3_cb = handle->mp3_cb;
                    if (mp3_cb) {
                        mp3_cb(NULL, handle->audio_data + handle->audio_frame_finish_len, handle->audio_data_len, MP3_REQ_RUNNING, NULL);
                    }
                }
                handle->audio_frame_finish_len = 0;
                handle->audio_frame_finish_offset = 0;
            } else {
                mp3_cb = handle->mp3_cb;
                if (mp3_cb) {
                    mp3_cb(NULL, handle->audio_data, handle->audio_data_len, MP3_REQ_RUNNING, NULL);
                }
            }

            handle->audio_data_len = 0;
        }
    }
    handle->skip_data = 1;
    mp3_cb = handle->mp3_cb;
    if (mp3_cb) {
        mp3_cb(NULL, handle->audio_data, handle->audio_data_len, MP3_REQ_FINISH, NULL);
    }
    // 发送请求并等待响应
    err = esp_http_client_perform(client);

    if (err == ESP_OK && esp_http_client_get_status_code(client) == 200) {
        ESP_LOGI(TAG, "HTTP post success");
    } else {
        handle->error_code = ALLINONE_ERROR_CODE_HTTP_ERROR;
        ESP_LOGE(TAG, "HTTP post request failed: %s, code: %d", esp_err_to_name(err), esp_http_client_get_status_code(client));
        err = ESP_FAIL;
    }

exit:
    xEventGroupWaitBits(handle->event, ALLINONE_STATUS_AUDIO_FINISH | EVENT_REQUEST_NEED_EXIT, pdFALSE, pdFALSE, portMAX_DELAY);
    if (handle->error_code != ALLINONE_ERROR_CODE_NONE) {
        xEventGroupSetBits(handle->event, ALLINONE_STATUS_ERROR);
    }
    if (xEventGroupGetBits(handle->event) & EVENT_REQUEST_NEED_EXIT) {
        handle->error_code = ALLINONE_ERROR_CODE_USER_EXIT;
    }
    esp_http_client_close(client);
    xEventGroupSetBits(handle->event, ALLINONE_STATUS_FINISH);
    xEventGroupWaitBits(handle->event, EVENT_REQUEST_NEED_EXIT, pdFALSE, pdTRUE, portMAX_DELAY);
    if (client != NULL) {
        esp_http_client_cleanup(client);
    }
    if (handle->chunk_data) {
        free(handle->chunk_data);
        handle->chunk_data = NULL;
    }
    if (handle->audio_data) {
        free(handle->audio_data);
        handle->audio_data = NULL;
    }
    if (xEventGroupGetBits(handle->event) & EVENT_HANDLE_ASYNC_DESTROY) {
        if (handle->rb != NULL) {
            while (1) {
                size_t item_size = 0;
                uint8_t* data = (uint8_t*)xRingbufferReceive(handle->rb, &item_size, 0);
                if (data == NULL) {
                    break;
                }
                vRingbufferReturnItem(handle->rb, data);
            }
            // 避免有RB在write，等待write完成后再delete
            vTaskDelay(pdMS_TO_TICKS(50));
            vRingbufferDeleteWithCaps(handle->rb);
            handle->rb = NULL;
        }
        vEventGroupDelete(handle->event);
        free(handle);
    } else {
        if (handle->rb != NULL) {
            vRingbufferDeleteWithCaps(handle->rb);
            handle->rb = NULL;
        }
        xEventGroupSetBits(handle->event, EVENT_REQUEST_EXIT_FINISH);
    }

#if configSUPPORT_STATIC_ALLOCATION && AI_TASK_IN_PSRAM
    vTaskDeleteWithCaps(NULL);
#else
    vTaskDelete(NULL);
#endif
}

aiha_allinone_handle_t* aiha_allinone_create_handle() {
    aiha_allinone_handle_t* handle = (aiha_allinone_handle_t*)qmsd_malloc(sizeof(aiha_allinone_handle_t));
    if (handle == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for handle");
        return NULL;
    }
    memset(handle, 0, sizeof(aiha_allinone_handle_t));
    handle->event = xEventGroupCreate();
    if (handle->event == NULL) {
        ESP_LOGE(TAG, "Failed to create event group");
        qmsd_free(handle);
        return NULL;
    }

    handle->error_code = ALLINONE_ERROR_CODE_NONE;

#ifdef CONFIG_SPIRAM
    handle->rb = xRingbufferCreateWithCaps(AI_ALLINONE_RB_SIZE, RINGBUF_TYPE_NOSPLIT, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    handle->rb = xRingbufferCreateWithCaps(AI_ALLINONE_RB_SIZE, RINGBUF_TYPE_NOSPLIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#endif

    handle->chunk_size = AI_CHUNK_STASH_SIZE;
    handle->chunk_data = (uint8_t*)qmsd_malloc(handle->chunk_size);
    handle->chunk_offset = 0;
    handle->mp3_cb = g_mp3_cb;
    xEventGroupSetBits(handle->event, ALLINONE_STATUS_RUNNING);

    if (qmsd_thread_create(aiha_request_task, "aiha_req", 4096, handle, 6, NULL, 0, AI_TASK_IN_PSRAM) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create request task");
        vEventGroupDelete(handle->event);
        qmsd_free(handle);
        return NULL;
    }

    return handle;
}

void aiha_allinone_write_audio_data(aiha_allinone_handle_t* handle, const uint8_t* data, uint32_t len, uint32_t timeout_ms) {
    if (handle == NULL) {
        ESP_LOGE(TAG, "Cannot add reference to NULL handle");
        return;
    }
    if (handle->rb == NULL) {
        ESP_LOGE(TAG, "all in one ringbuffer not initialized");
        return;
    }
    if (xEventGroupGetBits(handle->event) & EVENT_REQUEST_NEED_EXIT) {
        return;
    }
    if (timeout_ms != portMAX_DELAY) {
        timeout_ms = pdMS_TO_TICKS(timeout_ms);
    }
    xRingbufferSend(handle->rb, data, len, timeout_ms);
}

void aiha_allinone_write_audio_finish(aiha_allinone_handle_t* handle) {
    if (handle == NULL) {
        ESP_LOGE(TAG, "all in one handle not initialized");
        return;
    }
    xEventGroupSetBits(handle->event, ALLINONE_STATUS_AUDIO_FINISH);
}

void aiha_allinone_wait_finish(aiha_allinone_handle_t* handle, uint32_t timeout_ms) {
    if (handle == NULL) {
        ESP_LOGE(TAG, "all in one handle not initialized");
        return;
    }
    if (timeout_ms != portMAX_DELAY) {
        timeout_ms = pdMS_TO_TICKS(timeout_ms);
    }
    xEventGroupWaitBits(handle->event, ALLINONE_STATUS_FINISH, pdFALSE, pdFALSE, timeout_ms);
}

void aiha_allinone_destroy_handle(aiha_allinone_handle_t* handle) {
    if (handle == NULL) {
        ESP_LOGE(TAG, "all in one handle not initialized");
        return;
    }
    // if (handle->client != NULL) {
    //     esp_http_client_close(handle->client);
    // }

    xEventGroupSetBits(handle->event, EVENT_REQUEST_NEED_EXIT);
    xEventGroupWaitBits(handle->event, EVENT_REQUEST_EXIT_FINISH, pdFALSE, pdTRUE, portMAX_DELAY);
    vEventGroupDelete(handle->event);
    free(handle);
}

void aiha_allinone_destroy_handle_async(aiha_allinone_handle_t* handle) {
    if (handle == NULL) {
        ESP_LOGE(TAG, "all in one handle not initialized");
        return;
    }
    // if (handle->client) {
    //     esp_http_client_close(handle->client);
    // }
    xEventGroupSetBits(handle->event, EVENT_HANDLE_ASYNC_DESTROY | EVENT_REQUEST_NEED_EXIT);
}

void aiha_allinone_req_init() {
    aiha_allinone_semaphore = xSemaphoreCreateMutex();
}

void aiha_allinone_req_new(uint8_t destroy_last) {
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (aiha_allinone_handle_last != NULL) {
        // 先设置回调为NULL，避免回调到已释放的内存
        aiha_allinone_handle_last->mp3_cb = NULL;
        aiha_allinone_destroy_handle(aiha_allinone_handle_last);
        aiha_allinone_handle_last = NULL;
    }
    
    if (destroy_last) {
        if (aiha_allinone_handle_current != NULL) {
            // 先设置回调为NULL，避免回调到已释放的内存
            aiha_allinone_handle_current->mp3_cb = NULL;
            aiha_allinone_destroy_handle(aiha_allinone_handle_current);
            aiha_allinone_handle_current = NULL;
        }
    } else {
        if (aiha_allinone_handle_current != NULL) {
            aiha_allinone_handle_last = aiha_allinone_handle_current;
        }
    }
 
    aiha_allinone_handle_current = aiha_allinone_create_handle();
    xSemaphoreGive(aiha_allinone_semaphore);
}

void aiha_allinone_req_stop_last() {
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (aiha_allinone_handle_last != NULL) {
        aiha_allinone_handle_last->mp3_cb = NULL;
        aiha_allinone_destroy_handle(aiha_allinone_handle_last);
        aiha_allinone_handle_last = NULL;
    }
    xSemaphoreGive(aiha_allinone_semaphore);
}

void aiha_allinone_req_write_audio_data(const uint8_t* data, uint32_t len, uint32_t timeout_ms) {
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (aiha_allinone_handle_current == NULL) {
        ESP_LOGE(TAG, "all in one handle not initialized");
        xSemaphoreGive(aiha_allinone_semaphore);
        return;
    }
    uint32_t offset = 0;
    while (offset < len) {
        uint32_t write_len = len - offset;
        if (write_len > AI_ALLINONE_FRAME_LEN) {
            write_len = AI_ALLINONE_FRAME_LEN;
        }
        aiha_allinone_write_audio_data(aiha_allinone_handle_current, data + offset, write_len, timeout_ms);
        offset += write_len;
    }
    xSemaphoreGive(aiha_allinone_semaphore);
}

void aiha_allinone_req_write_audio_finish() {
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (aiha_allinone_handle_current == NULL) {
        ESP_LOGE(TAG, "all in one handle not initialized");
        xSemaphoreGive(aiha_allinone_semaphore);
        return;
    }
    aiha_allinone_write_audio_finish(aiha_allinone_handle_current);
    xSemaphoreGive(aiha_allinone_semaphore);
}

// 停止所有请求
void aiha_allinone_req_stop_all() {
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    aiha_allinone_handle_t* last = aiha_allinone_handle_last;
    aiha_allinone_handle_t* current = aiha_allinone_handle_current;
    aiha_allinone_handle_last = NULL;
    aiha_allinone_handle_current = NULL;
    if (last != NULL) {
        last->mp3_cb = NULL;
        xEventGroupSetBits(last->event, EVENT_REQUEST_NEED_EXIT);
    }
    if (current != NULL) {
        current->mp3_cb = NULL;
        xEventGroupSetBits(current->event, EVENT_REQUEST_NEED_EXIT);
    }
    xSemaphoreGive(aiha_allinone_semaphore);

    // The worker's SSE callback needs the same mutex to return to its cancel
    // check. Join only once the workers can acquire it and finish.
    if (last != NULL) aiha_allinone_destroy_handle(last);
    if (current != NULL) aiha_allinone_destroy_handle(current);
    ESP_LOGI(TAG, "aiha_allinone_req_stop_all");
}

void aiha_allinone_req_stop_all_async() {
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (aiha_allinone_handle_last != NULL) {
        aiha_allinone_handle_last->mp3_cb = NULL;
        aiha_allinone_destroy_handle_async(aiha_allinone_handle_last);
        aiha_allinone_handle_last = NULL;
    }
    if (aiha_allinone_handle_current != NULL) {
        aiha_allinone_handle_current->mp3_cb = NULL;
        aiha_allinone_destroy_handle_async(aiha_allinone_handle_current);
        aiha_allinone_handle_current = NULL;
    }
    xSemaphoreGive(aiha_allinone_semaphore);
}

bool aiha_allinone_req_get_xq_action(char* xq_action, uint8_t* xq_action_index) {
    uint8_t valid = 0;
    memset(xq_action, 0, 256);
    *xq_action_index = 0;
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (aiha_allinone_handle_current != NULL) {
        if (aiha_allinone_handle_current->xq_action_mask == 1) {
            valid = 1;
            strncpy(xq_action, aiha_allinone_handle_current->xq_action, 256 - 1);
            *xq_action_index = aiha_allinone_handle_current->xq_action_index;
            aiha_allinone_handle_current->xq_action_mask = 2;
        }
    }
    xSemaphoreGive(aiha_allinone_semaphore);
    return valid;
}

bool aiha_allinone_req_get_set_silent_mode(char* set_silent_mode, uint8_t* set_silent_mode_index) {
    uint8_t valid = 0;
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (aiha_allinone_handle_current != NULL) {
        if (aiha_allinone_handle_current->set_silent_mode_mask == 1) {
            valid = 1;
            strncpy(set_silent_mode, aiha_allinone_handle_current->set_silent_mode, 256 - 1);
            *set_silent_mode_index = aiha_allinone_handle_current->set_silent_mode_index;
            aiha_allinone_handle_current->set_silent_mode_mask = 2;
        }
    }
    xSemaphoreGive(aiha_allinone_semaphore);
    return valid;
}

bool aiha_allinone_req_get_expression(char* expression) {
    uint8_t valid = 0;
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (aiha_allinone_handle_current != NULL) {
        // Chat consumes only a standalone expression. Audio owns its own tag.
        if (!aiha_allinone_handle_current->reply_has_audio &&
            !aiha_allinone_handle_current->xq_action_mask &&
            !aiha_allinone_handle_current->set_silent_mode_mask &&
            aiha_allinone_handle_current->expression_mask == 1) {
            valid = 1;
            strncpy(expression, aiha_allinone_handle_current->expression, 256 - 1);
            aiha_allinone_handle_current->expression_mask = 2;
        }
    }
    xSemaphoreGive(aiha_allinone_semaphore);
    return valid;
}

allinone_status_t aiha_allinone_get_status() {
    EventBits_t event_bits = ALLINONE_STATUS_NOT_START;
    allinone_status_t result = ALLINONE_STATUS_ERROR;
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (aiha_allinone_handle_current == NULL) {
        event_bits = ALLINONE_STATUS_NOT_START;
    } else {
        event_bits = xEventGroupGetBits(aiha_allinone_handle_current->event);
    }
    xSemaphoreGive(aiha_allinone_semaphore);

    const allinone_status_t status_array[] = {
        ALLINONE_STATUS_ERROR,
        ALLINONE_STATUS_FINISH,
        ALLINONE_STATUS_TTS_FINISH,
        ALLINONE_STATUS_ANSWER_MP3_VALID,
        ALLINONE_STATUS_ANSWER_TEXT_VALID,
        ALLINONE_STATUS_ASR_FINISH,
        ALLINONE_STATUS_AUDIO_FINISH,
        ALLINONE_STATUS_ASR_VALID,
        ALLINONE_STATUS_AUDIO_START,
        ALLINONE_STATUS_RUNNING,
        ALLINONE_STATUS_NOT_START,
    };

    for (int i = 0; i < sizeof(status_array) / sizeof(status_array[0]); i++) {
        if (event_bits & status_array[i]) {
            return status_array[i];
        }
    }

    return result;
}

int aiha_allinone_is_empty() {
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    int empty = 1;
    if (aiha_allinone_handle_current != NULL) {
        empty = 0;
    }
    xSemaphoreGive(aiha_allinone_semaphore);
    return empty;
}

allinone_error_code_t aiha_allinone_get_error_code() {
    allinone_error_code_t error_code = ALLINONE_ERROR_CODE_NONE;
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (aiha_allinone_handle_current) {
        error_code = aiha_allinone_handle_current->error_code;
    }
    xSemaphoreGive(aiha_allinone_semaphore);
    return error_code;
}

void aiha_allinone_get_quest_answer(char* quest, char* answer) {
    xSemaphoreTake(aiha_allinone_semaphore, portMAX_DELAY);
    if (aiha_allinone_handle_current == NULL) {
        quest[0] = '\0';
        answer[0] = '\0';
        xSemaphoreGive(aiha_allinone_semaphore);
        return;
    }
    if (quest != NULL) {
        strncpy(quest, aiha_allinone_handle_current->question, AI_QUEST_STRING_SIZE - 1);
        quest[AI_QUEST_STRING_SIZE - 1] = '\0';
    }

    if (answer != NULL) {
        strncpy(answer, aiha_allinone_handle_current->answer, AI_RSP_STRING_SIZE - 1);
        answer[AI_RSP_STRING_SIZE - 1] = '\0';
    }
    xSemaphoreGive(aiha_allinone_semaphore);
}

void aiha_allinone_set_mp3_cb(aiha_request_mp3_cb_t cb) {
    g_mp3_cb = cb;
}

void aiha_allinone_set_asr_finish_cb(aiha_request_asr_finish_cb_t cb) {
    g_asr_finish_cb = cb;
}

void aiha_allinone_set_expression_cb(aiha_request_expression_cb_t cb) {
    g_expression_cb = cb;
}