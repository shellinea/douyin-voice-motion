#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "aiha_http_common.h"
#include "audio_player_user.h"
#include "offline_voice_language_config.h"
#include "storage_nvs.h"
#include "welcome_voice_sync.h"

extern esp_err_t esp_crt_bundle_attach(void *conf);

#define TAG "offline.sync"

#define HTTP_RESPONSE_MAX_SIZE 8192
#define HTTP_TIMEOUT_MS 15000
#define PLAYER_IDLE_TIMEOUT_MS 10000
#define SYNC_TASK_STACK_SIZE (16 * 1024)
#define SYNC_TASK_PRIORITY 4

#define OFFLINE_SYNC_NVS_KEY "offline_sync"
#ifndef S3_OFFLINE_PROMPT_VERSION
#define S3_OFFLINE_PROMPT_VERSION 7
#endif
#define OFFLINE_PROMPT_VERSION S3_OFFLINE_PROMPT_VERSION
#define OFFLINE_PATH_MAX_SIZE 96
#define OFFLINE_MARKER_MAGIC UINT32_C(0x4F46534D)
#define OFFLINE_MARKER_PATH "/littlefs/.offline_sync"
#define OFFLINE_MARKER_NEW_PATH "/littlefs/.offline_sync.new"

typedef struct {
    const char *name;
    const char *zh_text;
    const char *en_text;
    const char *ja_text;
} offline_prompt_t;

/*
 * Only customer-facing spoken prompts with a runtime playback path belong
 * here. Factory-test, unreachable and pure test audio keeps its original file.
 */
static const offline_prompt_t OFFLINE_PROMPTS[] = {
    {
        "welcome",
        "感谢使用深圳小播科技的 AI 仿生机器人，我是你的朋友小播",
        "Thank you for using VoiceBot's AI robot. I'm your friend VoiceBot.",
        "小播の AI ロボットをご利用いただきありがとうございます。友達の小播です。"
    },
    {
        "voice_sync_done",
        "离线语音已全部替换完成。",
        "All offline voice prompts have been updated.",
        "オフライン音声の更新が完了しました。"
    },
    {
        "wakeup",
        "我在呀",
        "I'm here.",
        "はい、ここにいます。"
    },
    {
        "cmd_detect",
        "好的",
        "Okay.",
        "はい。"
    },
    {
        "chat_end",
        "老板，我去休息了",
        "I'll take a break now.",
        "休憩しますね。"
    },
    {
        "chat_failed",
        "老板，我听不见，请您大声一点",
        "Sorry, I couldn't hear you. Please speak a little louder.",
        "すみません、聞き取れませんでした。もう少し大きな声で話してください。"
    },
    {
        "wifi_ap_not_found",
        "抱歉，我没有找到您要连接的WiFi。可能是5G网络，建议您切换到2.4G网络再试一下哦",
        "Sorry, I couldn't find the Wi-Fi network. It may be a 5 gigahertz network. Please switch to 2.4 gigahertz and try again.",
        "接続するWi-Fiが見つかりませんでした。5ギガヘルツのネットワークの可能性があります。2.4ギガヘルツに切り替えて、もう一度お試しください。"
    },
    {
        "wifi_connect",
        "太好了！WiFi连接成功，现在您可以开始使用了",
        "Great! Wi-Fi is connected. You can start using the device now.",
        "Wi-Fiに接続しました。これでご利用いただけます。"
    },
    {
        "wifi_failed",
        "抱歉，WiFi连接没有成功。让我们重新试一次好吗？",
        "Sorry, Wi-Fi didn't connect. Please try again.",
        "Wi-Fiに接続できませんでした。もう一度お試しください。"
    },
    {
        "wifi_sta_auth_failed",
        "WiFi密码似乎不太对，请您再仔细检查一下密码",
        "The Wi-Fi password seems incorrect. Please check it and try again.",
        "Wi-Fiのパスワードが正しくないようです。もう一度ご確認ください。"
    },
    {
        "wifi_not_connected",
        "老板，我的WiFi没有连接",
        "My Wi-Fi is not connected.",
        "Wi-Fiに接続されていません。"
    },
    {
        "wifi_not_cfg",
        "老板，请先帮我配置网络",
        "Please configure my network first.",
        "先にネットワークを設定してください。"
    },
    {
        "device_power_off",
        "关机成功",
        "Powering off.",
        "電源を切ります。"
    },
    {
        "power_low",
        "我饿啦要吃饭，我饿啦要吃饭，我饿啦要吃饭",
        "I'm hungry. Please charge me.",
        "おなかがすきました。充電してください。"
    },
    {
        "power_need_charge",
        "我很饿啦要吃肉，我很饿啦要吃肉，我很饿啦要吃肉",
        "I'm very hungry. Please charge me now.",
        "とてもおなかがすきました。すぐに充電してください。"
    },
    {
        "power_full",
        "我吃撑啦，我吃撑啦，我吃撑啦",
        "I'm full.",
        "おなかいっぱいです。"
    },
    {
        "s3_ota_start",
        "系统正在更新，请勿断开网络",
        "The system is updating. Please do not disconnect the network.",
        "システムを更新しています。ネットワークを切断しないでください。"
    },
    {
        "s3_ota_success",
        "系统更新成功",
        "System update completed.",
        "システムの更新が完了しました。"
    },
    {
        "s3_ota_failed",
        "系统更新失败",
        "System update failed.",
        "システムの更新に失敗しました。"
    },
    {
        "d1306_ota_start",
        "语音固件正在更新，请稍等",
        "The voice firmware is updating. Please wait.",
        "音声ファームウェアを更新しています。しばらくお待ちください。"
    },
    {
        "d1306_ota_end",
        "语音固件更新完成",
        "Voice firmware update completed.",
        "音声ファームウェアの更新が完了しました。"
    },
    {
        "offline_happy_ack",
        "好的，我这就做一个开心的表情",
        "Okay, I will make a happy expression now.",
        "はい、今からうれしい表情をします。"
    },
    {
        "voice_sync_start",
        "离线语音下载中，请稍候。",
        "Offline voice prompts are downloading. Please wait.",
        "オフライン音声をダウンロードしています。しばらくお待ちください。"
    },
};

#define OFFLINE_PROMPT_COUNT \
    (sizeof(OFFLINE_PROMPTS) / sizeof(OFFLINE_PROMPTS[0]))

static const char *offline_prompt_text(
    const offline_prompt_t *prompt,
    offline_voice_language_t language
)
{
    if (prompt == NULL) {
        return NULL;
    }

    switch (language) {
        case OFFLINE_VOICE_LANGUAGE_ENGLISH:
            return prompt->en_text;
        case OFFLINE_VOICE_LANGUAGE_JAPANESE:
            return prompt->ja_text;
        case OFFLINE_VOICE_LANGUAGE_CHINESE:
        default:
            return prompt->zh_text;
    }
}

typedef struct {
    uint32_t prompt_version;
    char voice_id[96];
    uint64_t completed_mask;
} offline_sync_state_t;

typedef struct {
    uint32_t magic;
    uint32_t prompt_version;
    char voice_id[96];
} offline_sync_marker_t;

typedef struct {
    char *data;
    size_t length;
    bool failed;
} http_response_buffer_t;

typedef struct {
    SemaphoreHandle_t done;
    esp_err_t result;
} welcome_sync_task_context_t;

static bool sync_completed_with_updates = false;

static void response_buffer_free(http_response_buffer_t *response)
{
    if (response == NULL) {
        return;
    }
    free(response->data);
    response->data = NULL;
    response->length = 0;
    response->failed = false;
}

static esp_err_t response_event_handler(esp_http_client_event_t *evt)
{
    http_response_buffer_t *response = (http_response_buffer_t *)evt->user_data;

    if (evt->event_id == HTTP_EVENT_ON_HEADER &&
        evt->header_key != NULL &&
        strcmp(evt->header_key, "Date") == 0) {
        http_sync_time_from_event(evt);
        return ESP_OK;
    }

    if (evt->event_id != HTTP_EVENT_ON_DATA || response == NULL ||
        evt->data == NULL || evt->data_len <= 0) {
        return ESP_OK;
    }

    if (response->failed ||
        response->length + (size_t)evt->data_len + 1 > HTTP_RESPONSE_MAX_SIZE) {
        response->failed = true;
        return ESP_FAIL;
    }

    char *new_data = realloc(
        response->data,
        response->length + (size_t)evt->data_len + 1
    );
    if (new_data == NULL) {
        response->failed = true;
        return ESP_ERR_NO_MEM;
    }

    response->data = new_data;
    memcpy(response->data + response->length, evt->data, evt->data_len);
    response->length += (size_t)evt->data_len;
    response->data[response->length] = '\0';
    return ESP_OK;
}

static esp_err_t aiha_post(
    const char *url,
    const char *content_type,
    const char *body,
    http_response_buffer_t *response
)
{
    if (url == NULL || content_type == NULL || body == NULL || response == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(response, 0, sizeof(*response));

    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .user_agent = "CATEYES",
        .timeout_ms = HTTP_TIMEOUT_MS,
        .event_handler = response_event_handler,
        .user_data = response,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        return ESP_ERR_NO_MEM;
    }

    esp_http_client_set_header(client, "Connection", "close");
    esp_http_client_set_header(client, "Content-Type", content_type);
    aiha_request_add_sign(client);
    esp_http_client_set_post_field(client, body, strlen(body));

    esp_err_t err = esp_http_client_perform(client);
    int status_code = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "POST failed: %s", esp_err_to_name(err));
        response_buffer_free(response);
        return err;
    }
    if (status_code != 200) {
        ESP_LOGE(TAG, "POST returned HTTP %d", status_code);
        response_buffer_free(response);
        return ESP_FAIL;
    }
    if (response->failed || response->data == NULL || response->length == 0) {
        ESP_LOGE(TAG, "Invalid or oversized HTTP response");
        response_buffer_free(response);
        return ESP_FAIL;
    }

    return ESP_OK;
}

static cJSON *parse_data_object(cJSON *root, cJSON **owned_data)
{
    *owned_data = NULL;
    cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (cJSON_IsObject(data)) {
        return data;
    }
    if (cJSON_IsString(data) && data->valuestring != NULL) {
        *owned_data = cJSON_Parse(data->valuestring);
        if (cJSON_IsObject(*owned_data)) {
            return *owned_data;
        }
    }
    return NULL;
}

static esp_err_t fetch_current_voice_id(char *voice_id, size_t voice_id_size)
{
    if (voice_id == NULL || voice_id_size == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    char url[160];
    int written = snprintf(
        url,
        sizeof(url),
        "http://%s.llm.aiha.cloud:8099/dsse/hello",
        aiha_get_production_id()
    );
    if (written < 0 || written >= (int)sizeof(url)) {
        return ESP_ERR_INVALID_SIZE;
    }

    static const char hello_body[] =
        "{"
        "\"type\":\"hello\","
        "\"version\":\"1\","
        "\"transport\":\"http\","
        "\"audio_params\":{"
        "\"format\":\"aac\","
        "\"sample_rate\":16000,"
        "\"channels\":1,"
        "\"frame_duration\":60"
        "}"
        "}";

    http_response_buffer_t response;
    esp_err_t err = aiha_post(
        url,
        "application/json",
        hello_body,
        &response
    );
    if (err != ESP_OK) {
        return err;
    }

    cJSON *root = cJSON_Parse(response.data);
    if (root == NULL) {
        ESP_LOGE(TAG, "Failed to parse hello response");
        response_buffer_free(&response);
        return ESP_FAIL;
    }

    cJSON *owned_data = NULL;
    cJSON *data = parse_data_object(root, &owned_data);
    cJSON *tts_config = data != NULL
        ? cJSON_GetObjectItemCaseSensitive(data, "ttsConfig")
        : NULL;
    cJSON *voice = cJSON_IsObject(tts_config)
        ? cJSON_GetObjectItemCaseSensitive(tts_config, "ttsVoiceId")
        : NULL;

    if (!cJSON_IsString(voice) || voice->valuestring == NULL ||
        voice->valuestring[0] == '\0' ||
        strlen(voice->valuestring) >= voice_id_size) {
        ESP_LOGE(TAG, "ttsVoiceId missing or too long in hello response");
        cJSON_Delete(owned_data);
        cJSON_Delete(root);
        response_buffer_free(&response);
        return ESP_FAIL;
    }

    strcpy(voice_id, voice->valuestring);
    ESP_LOGI(TAG, "Current AIHA voice: %s", voice_id);

    cJSON_Delete(owned_data);
    cJSON_Delete(root);
    response_buffer_free(&response);
    return ESP_OK;
}

static esp_err_t request_audio_url(
    const char *text,
    char *audio_url,
    size_t audio_url_size
)
{
    if (text == NULL || audio_url == NULL || audio_url_size == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    char url[192];
    int written = snprintf(
        url,
        sizeof(url),
        "http://%s.llm.aiha.cloud:8099/dsse/tts/url_ret/%s",
        aiha_get_production_id(),
        aiha_get_device_id()
    );
    if (written < 0 || written >= (int)sizeof(url)) {
        return ESP_ERR_INVALID_SIZE;
    }

    http_response_buffer_t response;
    esp_err_t err = aiha_post(
        url,
        "text/plain; charset=utf-8",
        text,
        &response
    );
    if (err != ESP_OK) {
        return err;
    }

    cJSON *root = cJSON_Parse(response.data);
    cJSON *data = root != NULL
        ? cJSON_GetObjectItemCaseSensitive(root, "data")
        : NULL;
    if (!cJSON_IsString(data) || data->valuestring == NULL ||
        data->valuestring[0] == '\0' ||
        strlen(data->valuestring) >= audio_url_size) {
        ESP_LOGE(TAG, "MP3 URL missing or too long in TTS response");
        cJSON_Delete(root);
        response_buffer_free(&response);
        return ESP_FAIL;
    }

    strcpy(audio_url, data->valuestring);
    cJSON_Delete(root);
    response_buffer_free(&response);
    return ESP_OK;
}

static bool is_valid_mp3_header(const unsigned char *header, size_t length)
{
    if (header == NULL || length < 3) {
        return false;
    }
    if (memcmp(header, "ID3", 3) == 0) {
        return true;
    }
    return header[0] == 0xFF && (header[1] & 0xE0) == 0xE0;
}

static esp_err_t download_mp3(const char *url, const char *path)
{
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open MP3 URL: %s", esp_err_to_name(err));
        esp_http_client_cleanup(client);
        return err;
    }

    int64_t expected_length = esp_http_client_fetch_headers(client);
    int status_code = esp_http_client_get_status_code(client);
    if (status_code != 200) {
        ESP_LOGE(TAG, "MP3 download returned HTTP %d", status_code);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }

    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Failed to open %s: errno=%d", path, errno);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }

    unsigned char buffer[1024];
    unsigned char header[3] = {0};
    size_t total = 0;
    bool failed = false;

    while (true) {
        int read_length = esp_http_client_read(
            client,
            (char *)buffer,
            sizeof(buffer)
        );
        if (read_length < 0) {
            ESP_LOGE(TAG, "MP3 download read failed");
            failed = true;
            break;
        }
        if (read_length == 0) {
            break;
        }

        if (total < sizeof(header)) {
            size_t copy_length = sizeof(header) - total;
            if (copy_length > (size_t)read_length) {
                copy_length = (size_t)read_length;
            }
            memcpy(header + total, buffer, copy_length);
        }

        if (fwrite(buffer, 1, (size_t)read_length, file) !=
            (size_t)read_length) {
            ESP_LOGE(TAG, "Failed to write MP3 to LittleFS");
            failed = true;
            break;
        }
        total += (size_t)read_length;
    }

    if (ferror(file) != 0 || fflush(file) != 0 ||
        fsync(fileno(file)) != 0) {
        failed = true;
    }
    fclose(file);
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (failed || total < 128 ||
        (expected_length > 0 && total != (size_t)expected_length) ||
        !is_valid_mp3_header(header, sizeof(header))) {
        ESP_LOGE(
            TAG,
            "Invalid MP3: bytes=%u expected=%lld",
            (unsigned int)total,
            (long long)expected_length
        );
        remove(path);
        return ESP_FAIL;
    }

    ESP_LOGI(
        TAG,
        "Downloaded %s: %u bytes",
        path,
        (unsigned int)total
    );
    return ESP_OK;
}

static esp_err_t make_prompt_paths(
    const offline_prompt_t *prompt,
    char *final_path,
    char *new_path,
    char *backup_path
)
{
    int final_length = snprintf(
        final_path,
        OFFLINE_PATH_MAX_SIZE,
        "/littlefs/%s.mp3",
        prompt->name
    );
    int new_length = snprintf(
        new_path,
        OFFLINE_PATH_MAX_SIZE,
        "/littlefs/%s.mp3.new",
        prompt->name
    );
    int backup_length = snprintf(
        backup_path,
        OFFLINE_PATH_MAX_SIZE,
        "/littlefs/%s.mp3.bak",
        prompt->name
    );
    if (final_length < 0 || final_length >= OFFLINE_PATH_MAX_SIZE ||
        new_length < 0 || new_length >= OFFLINE_PATH_MAX_SIZE ||
        backup_length < 0 || backup_length >= OFFLINE_PATH_MAX_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

static bool regular_file_exists(const char *path)
{
    struct stat file_stat;
    return path != NULL &&
           stat(path, &file_stat) == 0 &&
           S_ISREG(file_stat.st_mode);
}

static void play_offline_sync_start_prompt(void)
{
    static const char *const prompt_path = "/littlefs/voice_sync_start.mp3";
    if (!regular_file_exists(prompt_path)) {
        ESP_LOGW(TAG, "Offline-sync start prompt is not available yet");
        return;
    }

    ESP_LOGI(TAG, "Playing offline voice download prompt");
    audio_player_play_url("file://littlefs/voice_sync_start.mp3", 1);
    vTaskDelay(pdMS_TO_TICKS(500));
    while (audio_player_in_running()) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void recover_interrupted_replace(const offline_prompt_t *prompt)
{
    char final_path[OFFLINE_PATH_MAX_SIZE];
    char new_path[OFFLINE_PATH_MAX_SIZE];
    char backup_path[OFFLINE_PATH_MAX_SIZE];
    if (make_prompt_paths(prompt, final_path, new_path, backup_path) != ESP_OK) {
        return;
    }

    remove(new_path);

    bool final_exists = regular_file_exists(final_path);
    bool backup_exists = regular_file_exists(backup_path);
    if (!final_exists && backup_exists) {
        if (rename(backup_path, final_path) != 0) {
            ESP_LOGE(
                TAG,
                "Failed to restore %s backup: errno=%d",
                prompt->name,
                errno
            );
        }
    } else if (final_exists && backup_exists) {
        remove(backup_path);
    }
}

static esp_err_t wait_for_player_idle(void)
{
    int waited_ms = 0;
    while (audio_player_in_running()) {
        if (waited_ms >= PLAYER_IDLE_TIMEOUT_MS) {
            ESP_LOGW(TAG, "Audio player remained busy; defer replacement");
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
        waited_ms += 100;
    }
    return ESP_OK;
}

static esp_err_t replace_prompt_safely(const offline_prompt_t *prompt)
{
    char final_path[OFFLINE_PATH_MAX_SIZE];
    char new_path[OFFLINE_PATH_MAX_SIZE];
    char backup_path[OFFLINE_PATH_MAX_SIZE];
    esp_err_t err = make_prompt_paths(
        prompt,
        final_path,
        new_path,
        backup_path
    );
    if (err != ESP_OK) {
        return err;
    }

    err = wait_for_player_idle();
    if (err != ESP_OK) {
        return err;
    }

    remove(backup_path);
    bool had_original = regular_file_exists(final_path);
    if (had_original && rename(final_path, backup_path) != 0) {
        ESP_LOGE(
            TAG,
            "Failed to back up %s: errno=%d",
            prompt->name,
            errno
        );
        return ESP_FAIL;
    }

    if (rename(new_path, final_path) != 0) {
        ESP_LOGE(
            TAG,
            "Failed to activate new %s: errno=%d",
            prompt->name,
            errno
        );
        if (had_original && rename(backup_path, final_path) != 0) {
            ESP_LOGE(
                TAG,
                "Failed to restore %s: errno=%d",
                prompt->name,
                errno
            );
        }
        return ESP_FAIL;
    }

    if (had_original) {
        remove(backup_path);
    }
    return ESP_OK;
}

static bool prompt_file_exists(const offline_prompt_t *prompt)
{
    char final_path[OFFLINE_PATH_MAX_SIZE];
    char new_path[OFFLINE_PATH_MAX_SIZE];
    char backup_path[OFFLINE_PATH_MAX_SIZE];
    if (make_prompt_paths(
            prompt,
            final_path,
            new_path,
            backup_path
        ) != ESP_OK) {
        return false;
    }
    return regular_file_exists(final_path);
}

static bool all_prompt_files_exist(void)
{
    for (size_t i = 0; i < OFFLINE_PROMPT_COUNT; ++i) {
        if (!prompt_file_exists(&OFFLINE_PROMPTS[i])) {
            ESP_LOGW(
                TAG,
                "Offline prompt file is missing: %s.mp3",
                OFFLINE_PROMPTS[i].name
            );
            return false;
        }
    }
    return true;
}

static bool sync_marker_matches(const char *voice_id)
{
    offline_sync_marker_t marker = {0};
    FILE *file = fopen(OFFLINE_MARKER_PATH, "rb");
    if (file == NULL) {
        return false;
    }
    size_t read_size = fread(&marker, 1, sizeof(marker), file);
    bool read_failed = ferror(file) != 0;
    fclose(file);

    return !read_failed &&
           read_size == sizeof(marker) &&
           marker.magic == OFFLINE_MARKER_MAGIC &&
           marker.prompt_version == OFFLINE_PROMPT_VERSION &&
           strcmp(marker.voice_id, voice_id) == 0;
}

static esp_err_t write_sync_marker(const char *voice_id)
{
    offline_sync_marker_t marker = {
        .magic = OFFLINE_MARKER_MAGIC,
        .prompt_version = OFFLINE_PROMPT_VERSION,
    };
    snprintf(marker.voice_id, sizeof(marker.voice_id), "%s", voice_id);

    remove(OFFLINE_MARKER_NEW_PATH);
    FILE *file = fopen(OFFLINE_MARKER_NEW_PATH, "wb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Cannot create offline sync marker: errno=%d", errno);
        return ESP_FAIL;
    }

    bool failed =
        fwrite(&marker, 1, sizeof(marker), file) != sizeof(marker) ||
        fflush(file) != 0 ||
        fsync(fileno(file)) != 0;
    fclose(file);
    if (failed) {
        remove(OFFLINE_MARKER_NEW_PATH);
        return ESP_FAIL;
    }

    remove(OFFLINE_MARKER_PATH);
    if (rename(OFFLINE_MARKER_NEW_PATH, OFFLINE_MARKER_PATH) != 0) {
        ESP_LOGE(TAG, "Cannot activate offline sync marker: errno=%d", errno);
        remove(OFFLINE_MARKER_NEW_PATH);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t synchronize_prompt(
    const offline_prompt_t *prompt,
    offline_voice_language_t language
)
{
    char final_path[OFFLINE_PATH_MAX_SIZE];
    char new_path[OFFLINE_PATH_MAX_SIZE];
    char backup_path[OFFLINE_PATH_MAX_SIZE];
    esp_err_t err = make_prompt_paths(
        prompt,
        final_path,
        new_path,
        backup_path
    );
    if (err != ESP_OK) {
        return err;
    }

    const char *prompt_text = offline_prompt_text(prompt, language);
    if (prompt_text == NULL || prompt_text[0] == '\0') {
        ESP_LOGE(TAG, "Prompt text is missing for %s.mp3", prompt->name);
        return ESP_ERR_INVALID_ARG;
    }

    char audio_url[512] = {0};
    err = request_audio_url(prompt_text, audio_url, sizeof(audio_url));
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "Cannot generate %s.mp3; keep existing file",
            prompt->name
        );
        return err;
    }

    remove(new_path);
    err = download_mp3(audio_url, new_path);
    if (err != ESP_OK) {
        return err;
    }

    err = replace_prompt_safely(prompt);
    if (err != ESP_OK) {
        remove(new_path);
        return err;
    }

    ESP_LOGI(TAG, "Synchronized %s.mp3", prompt->name);
    return ESP_OK;
}

esp_err_t welcome_voice_sync_once(void)
{
    sync_completed_with_updates = false;

    if (OFFLINE_PROMPT_COUNT > 64) {
        ESP_LOGE(TAG, "Too many offline prompts");
        return ESP_ERR_INVALID_SIZE;
    }

    for (size_t i = 0; i < OFFLINE_PROMPT_COUNT; ++i) {
        recover_interrupted_replace(&OFFLINE_PROMPTS[i]);
    }

    char current_voice[96] = {0};
    esp_err_t err = fetch_current_voice_id(
        current_voice,
        sizeof(current_voice)
    );
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Cannot read current voice; keep existing offline MP3s");
        return err;
    }
    offline_voice_language_t current_language =
        offline_voice_language_from_id(current_voice);
    ESP_LOGI(
        TAG,
        "Offline prompt language: %s",
        offline_voice_language_name(current_language)
    );

    bool marker_matches = sync_marker_matches(current_voice);
    if (marker_matches && all_prompt_files_exist()) {
        ESP_LOGI(
            TAG,
            "Offline prompts already synchronized for voice %s; skip downloads",
            current_voice
        );
        return ESP_OK;
    }

    offline_sync_state_t state = {0};
    offline_sync_state_t *stored_state = NULL;
    uint32_t stored_state_size = sizeof(*stored_state);
    err = storage_nvs_read_blob(
        OFFLINE_SYNC_NVS_KEY,
        (void **)&stored_state,
        &stored_state_size
    );
    if (err == ESP_OK && stored_state != NULL &&
        stored_state_size == sizeof(*stored_state)) {
        state = *stored_state;
    }
    free(stored_state);

    if (state.prompt_version != OFFLINE_PROMPT_VERSION ||
        strcmp(state.voice_id, current_voice) != 0) {
        remove(OFFLINE_MARKER_PATH);
        remove(OFFLINE_MARKER_NEW_PATH);
        memset(&state, 0, sizeof(state));
        state.prompt_version = OFFLINE_PROMPT_VERSION;
        snprintf(state.voice_id, sizeof(state.voice_id), "%s", current_voice);
        err = storage_nvs_write_blob(
            OFFLINE_SYNC_NVS_KEY,
            &state,
            sizeof(state)
        );
        if (err != ESP_OK) {
            ESP_LOGW(
                TAG,
                "Cannot initialize offline sync progress: %s",
                esp_err_to_name(err)
            );
        }
    }

    uint64_t required_mask =
        (UINT64_C(1) << OFFLINE_PROMPT_COUNT) - UINT64_C(1);
    for (size_t i = 0; i < OFFLINE_PROMPT_COUNT; ++i) {
        uint64_t bit = UINT64_C(1) << i;
        if ((state.completed_mask & bit) != 0 &&
            !prompt_file_exists(&OFFLINE_PROMPTS[i])) {
            state.completed_mask &= ~bit;
        }
    }

    /*
     * A full firmware flash rewrites the LittleFS resource partition but may
     * preserve NVS. Without the LittleFS marker, a full NVS mask must not be
     * trusted because the MP3s may have reverted to factory resources.
     */
    if (!marker_matches && state.completed_mask == required_mask) {
        ESP_LOGI(
            TAG,
            "Completion marker is absent; rebuild offline prompts once"
        );
        state.completed_mask = 0;
        err = storage_nvs_write_blob(
            OFFLINE_SYNC_NVS_KEY,
            &state,
            sizeof(state)
        );
        if (err != ESP_OK) {
            ESP_LOGW(
                TAG,
                "Cannot reset offline sync progress: %s",
                esp_err_to_name(err)
            );
        }
    }

    if (state.completed_mask == required_mask) {
        err = write_sync_marker(current_voice);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Offline prompts match, but marker write failed");
        }
        ESP_LOGI(
            TAG,
            "All %u offline prompts already match voice %s",
            (unsigned int)OFFLINE_PROMPT_COUNT,
            current_voice
        );
        return ESP_OK;
    }

    size_t success_count = 0;
    size_t failure_count = 0;
    size_t sync_start_index = OFFLINE_PROMPT_COUNT;
    for (size_t i = 0; i < OFFLINE_PROMPT_COUNT; ++i) {
        if (strcmp(OFFLINE_PROMPTS[i].name, "voice_sync_start") == 0) {
            sync_start_index = i;
            break;
        }
    }

    bool has_pending_content = false;
    for (size_t i = 0; i < OFFLINE_PROMPT_COUNT; ++i) {
        if (i != sync_start_index &&
            (state.completed_mask & (UINT64_C(1) << i)) == 0) {
            has_pending_content = true;
            break;
        }
    }

    if (has_pending_content && sync_start_index < OFFLINE_PROMPT_COUNT) {
        uint64_t sync_start_bit = UINT64_C(1) << sync_start_index;
        if ((state.completed_mask & sync_start_bit) == 0 &&
            !prompt_file_exists(&OFFLINE_PROMPTS[sync_start_index])) {
            ESP_LOGI(TAG, "Preparing offline voice download prompt");
            err = synchronize_prompt(
                &OFFLINE_PROMPTS[sync_start_index],
                current_language
            );
            if (err == ESP_OK) {
                state.completed_mask |= sync_start_bit;
                ++success_count;
                err = storage_nvs_write_blob(
                    OFFLINE_SYNC_NVS_KEY,
                    &state,
                    sizeof(state)
                );
                if (err != ESP_OK) {
                    ++failure_count;
                    ESP_LOGW(TAG, "Cannot save offline-sync prompt progress: %s",
                             esp_err_to_name(err));
                }
            } else {
                ++failure_count;
                ESP_LOGW(TAG, "Cannot prepare offline voice download prompt: %s",
                         esp_err_to_name(err));
            }
        }
        play_offline_sync_start_prompt();
    }

    for (size_t i = 0; i < OFFLINE_PROMPT_COUNT; ++i) {
        uint64_t bit = UINT64_C(1) << i;
        if ((state.completed_mask & bit) != 0) {
            continue;
        }

        ESP_LOGI(
            TAG,
            "Synchronizing offline prompt %u/%u: %s.mp3",
            (unsigned int)(i + 1),
            (unsigned int)OFFLINE_PROMPT_COUNT,
            OFFLINE_PROMPTS[i].name
        );
        err = synchronize_prompt(
            &OFFLINE_PROMPTS[i],
            current_language
        );
        if (err != ESP_OK) {
            ++failure_count;
            ESP_LOGW(
                TAG,
                "Deferred %s.mp3: %s",
                OFFLINE_PROMPTS[i].name,
                esp_err_to_name(err)
            );
            continue;
        }

        state.completed_mask |= bit;
        ++success_count;
        err = storage_nvs_write_blob(
            OFFLINE_SYNC_NVS_KEY,
            &state,
            sizeof(state)
        );
        if (err != ESP_OK) {
            ++failure_count;
            ESP_LOGW(
                TAG,
                "Cannot save progress after %s.mp3: %s",
                OFFLINE_PROMPTS[i].name,
                esp_err_to_name(err)
            );
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    ESP_LOGI(
        TAG,
        "Offline prompt sync finished: updated=%u deferred=%u",
        (unsigned int)success_count,
        (unsigned int)failure_count
    );
    if (state.completed_mask != required_mask) {
        return ESP_FAIL;
    }

    err = write_sync_marker(current_voice);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "All prompts updated, but completion marker write failed");
        return err;
    }
    sync_completed_with_updates = success_count > 0;
    return ESP_OK;
}

static void welcome_voice_sync_task(void *arg)
{
    welcome_sync_task_context_t *context =
        (welcome_sync_task_context_t *)arg;

    context->result = welcome_voice_sync_once();
    ESP_LOGI(
        TAG,
        "Worker minimum free stack: %u bytes",
        (unsigned int)uxTaskGetStackHighWaterMark(NULL)
    );
    xSemaphoreGive(context->done);
    vTaskDelete(NULL);
}

esp_err_t welcome_voice_sync_run_task(void)
{
    welcome_sync_task_context_t *context = calloc(1, sizeof(*context));
    if (context == NULL) {
        return ESP_ERR_NO_MEM;
    }

    context->done = xSemaphoreCreateBinary();
    if (context->done == NULL) {
        free(context);
        return ESP_ERR_NO_MEM;
    }

    BaseType_t created = xTaskCreate(
        welcome_voice_sync_task,
        "welcome_sync",
        SYNC_TASK_STACK_SIZE,
        context,
        SYNC_TASK_PRIORITY,
        NULL
    );
    if (created != pdPASS) {
        vSemaphoreDelete(context->done);
        free(context);
        return ESP_ERR_NO_MEM;
    }

    xSemaphoreTake(context->done, portMAX_DELAY);
    esp_err_t result = context->result;
    vSemaphoreDelete(context->done);
    free(context);
    return result;
}

bool welcome_voice_sync_had_updates(void)
{
    return sync_completed_with_updates;
}
