#include "live_comment.h"
#include "sdkconfig.h"

#ifdef CONFIG_LIVE_COMMENT_ENABLE

#include <stdio.h>
#include <stdbool.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "audio_player_user.h"
#include "audio_hardware.h"
#include "chat_continuous.h"
#include "aiha_http_common.h"
#include "qmsd_motor.h"
#include "runing_motor.h"

static const char *TAG = "live_comment";

#define LIVE_PROTOCOL_VERSION CONFIG_LIVE_COMMENT_PROTOCOL_VERSION
#define STATE_INTERVAL_MS CONFIG_LIVE_COMMENT_STATE_INTERVAL_MS
#define PLAY_START_WAIT_MS CONFIG_LIVE_COMMENT_PLAY_START_MS
#define PLAY_MAX_MS CONFIG_LIVE_COMMENT_PLAY_MAX_MS
#define STOP_CONFIRM_MS CONFIG_LIVE_COMMENT_STOP_CONFIRM_MS

static bool started;
static char s_boot_id[33];
static uint32_t s_state_seq;
static uint32_t s_owner_generation;

/** 一次派发尝试的身份，用于 ACK 校验与迟到 ACK 隔离。 */
typedef struct {
    char task_id[160];
    char dispatch_id[40];
    char gateway_epoch[40];
    char device_boot_id[40];
    uint32_t owner_generation;
    bool started_ack;
} lease_t;

static lease_t s_lease;

typedef enum {
    PLAY_RESULT_DONE = 0,
    PLAY_RESULT_PREEMPTED,
    PLAY_RESULT_START_FAILED,
    PLAY_RESULT_TIMEOUT,
    PLAY_RESULT_ERROR,
} play_result_t;

static uint32_t now_ms(void) {
    return pdTICKS_TO_MS(xTaskGetTickCount());
}

static void make_boot_id(void) {
    /* 每次启动都不同：网关用它区分“设备重启”和“同一进程的迟到事件”。 */
    snprintf(s_boot_id, sizeof(s_boot_id), "%08" PRIx32 "%08" PRIx32,
             (uint32_t)esp_random(), (uint32_t)esp_random());
}

/* ------------------------------------------------------------------ HTTP */

typedef struct { char body[4096]; size_t used; } reply_buf_t;

static esp_err_t on_data(esp_http_client_event_t *event) {
    if (event->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
    reply_buf_t *buf = event->user_data;
    if (!buf || buf->used + event->data_len >= sizeof(buf->body)) return ESP_FAIL;
    memcpy(buf->body + buf->used, event->data, event->data_len);
    buf->used += event->data_len;
    buf->body[buf->used] = 0;
    return ESP_OK;
}

static int request(const char *path, const char *post, reply_buf_t *reply, int timeout_ms) {
    char url[256];
    snprintf(url, sizeof(url), "%s%s", CONFIG_LIVE_COMMENT_GATEWAY_URL, path);
    esp_http_client_config_t config = {
        .url = url, .timeout_ms = timeout_ms, .event_handler = reply ? on_data : NULL, .user_data = reply,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return -1;
    char auth[160];
    snprintf(auth, sizeof(auth), "Bearer %s", CONFIG_LIVE_COMMENT_DEVICE_TOKEN);
    esp_http_client_set_header(client, "Authorization", auth);
    char protocol[8];
    snprintf(protocol, sizeof(protocol), "%d", LIVE_PROTOCOL_VERSION);
    esp_http_client_set_header(client, "X-Live-Protocol", protocol);
    esp_http_client_set_header(client, "X-Device-Boot-Id", s_boot_id);
    if (strcmp(path, "/device/next") == 0) {
        esp_http_client_set_header(client, "X-AIHA-Device-Id", aiha_get_device_id());
    }
    if (post) {
        esp_http_client_set_method(client, HTTP_METHOD_POST);
        esp_http_client_set_header(client, "Content-Type", "application/json");
        esp_http_client_set_post_field(client, post, strlen(post));
    }
    esp_err_t err = esp_http_client_perform(client);
    int status = err == ESP_OK ? esp_http_client_get_status_code(client) : -1;
    esp_http_client_cleanup(client);
    return status;
}

/** 带身份校验的 ACK：字段与网关登记的派发记录一一对应。 */
static void send_ack(const char *status, const char *reason, bool stop_confirmed) {
    if (!s_lease.task_id[0]) return;
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "task_id", s_lease.task_id);
    cJSON_AddStringToObject(body, "id", s_lease.task_id);
    if (s_lease.dispatch_id[0]) cJSON_AddStringToObject(body, "dispatch_id", s_lease.dispatch_id);
    if (s_lease.gateway_epoch[0]) cJSON_AddStringToObject(body, "gateway_epoch", s_lease.gateway_epoch);
    cJSON_AddStringToObject(body, "device_boot_id", s_boot_id);
    cJSON_AddNumberToObject(body, "owner_generation", s_lease.owner_generation);
    cJSON_AddStringToObject(body, "status", status);
    if (reason) cJSON_AddStringToObject(body, "reason", reason);
    if (stop_confirmed) cJSON_AddBoolToObject(body, "stop_confirmed", true);
    char *json = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    if (!json) return;
    for (int attempt = 0; attempt < 3; ++attempt) {
        int code = request("/device/ack", json, NULL, 3000);
        if (code == 200 || code == 409) break; /* 409：身份冲突已由网关审计，不重试 */
        ESP_LOGW(TAG, "ACK %s(%s) attempt %d failed: HTTP %d", s_lease.task_id, status, attempt + 1, code);
        if (attempt < 2) vTaskDelay(pdMS_TO_TICKS(200));
    }
    free(json);
}

static void send_state(void) {
    bool manual = chat_manual_busy() != 0;
    cJSON *body = cJSON_CreateObject();
    cJSON_AddNumberToObject(body, "protocol_version", LIVE_PROTOCOL_VERSION);
    cJSON_AddStringToObject(body, "device_boot_id", s_boot_id);
    cJSON_AddNumberToObject(body, "state_seq", ++s_state_seq);
    cJSON_AddBoolToObject(body, "manual_busy", manual);
    cJSON_AddStringToObject(body, "manual_phase", chat_manual_phase());
    cJSON_AddStringToObject(body, "owner", manual ? "MANUAL" : (s_lease.task_id[0] ? "COMMENT" : "NONE"));
    cJSON_AddNumberToObject(body, "owner_generation", s_owner_generation);
    if (s_lease.task_id[0]) {
        cJSON_AddStringToObject(body, "task_id", s_lease.task_id);
        if (s_lease.dispatch_id[0]) cJSON_AddStringToObject(body, "dispatch_id", s_lease.dispatch_id);
    }
    char *json = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    if (json) {
        (void)request("/device/state", json, NULL, 2500);
        free(json);
    }
}

/* ------------------------------------------------------------- 播放判定 */

/**
 * 实际播完 = 当前任务 + 当前播放代次 + 数据发送结束 + 本地缓冲排空 + 硬件播放空闲确认。
 * 任何单一项（模型结束、HTTP 结束、pipeline 完成、ringbuffer 空）都不能单独作为播完。
 */
static bool playback_complete(uint32_t play_gen) {
    if (audio_player_generation() != play_gen) return false;
    if (audio_player_output_active()) return false;
    if (audio_player_get_remaining_size() != 0) return false;
    return audio_hardware_player_idle_confirmed();
}

static const char *valid_expression(const cJSON *item) {
    static const char *const names[] = {
        "Happy", "Surprised", "Angry", "Aggrieved", "Sleepy", "Disdain",
        "Cute", "Quirky", "Confident", "GradualOpenEyes", "Peek",
    };
    if (cJSON_IsString(item) && item->valuestring) {
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            if (strcmp(item->valuestring, names[i]) == 0) return names[i];
        }
    }
    return "Happy";
}

/** 停止当前输出；失败表示“无法证明已停”，上层必须按故障处理而不是当作播完。 */
static bool stop_output_confirmed(void) {
    if (audio_player_stop_and_wait_timeout(STOP_CONFIRM_MS) != ESP_OK) {
        ESP_LOGE(TAG, "stop not confirmed within %d ms", STOP_CONFIRM_MS);
        return false;
    }
    return true;
}

/**
 * 播放一条已领取的任务。
 * 返回 PREEMPTED 时由调用方决定 deferred（未起播）还是 interrupted（已起播）。
 */
static play_result_t play_task(const cJSON *root, bool *started_out) {
    const cJSON *url = cJSON_GetObjectItemCaseSensitive(root, "audio_url");
    const cJSON *ttl = cJSON_GetObjectItemCaseSensitive(root, "ttl_ms");
    const cJSON *start_wait = cJSON_GetObjectItemCaseSensitive(root, "play_start_wait_ms");
    const cJSON *expression = cJSON_GetObjectItemCaseSensitive(root, "expression");

    if (!cJSON_IsString(url) || !url->valuestring ||
        strncmp(url->valuestring, "http://", 7) != 0 || strlen(url->valuestring) >= 512) {
        return PLAY_RESULT_ERROR;
    }
    uint32_t start_ms = (cJSON_IsNumber(start_wait) && start_wait->valuedouble > 100)
                            ? (uint32_t)start_wait->valuedouble : PLAY_START_WAIT_MS;
    uint32_t max_ms = (cJSON_IsNumber(ttl) && ttl->valuedouble > 1000)
                          ? (uint32_t)ttl->valuedouble : PLAY_MAX_MS;

    if (!stop_output_confirmed()) return PLAY_RESULT_START_FAILED;

    uint32_t force_before = audio_hardware_get_force_stop_seq();
    audio_player_play_url(url->valuestring, 1);
    uint32_t play_gen = audio_player_generation();

    uint32_t begin = now_ms();
    bool confirmed = false;
    while (now_ms() - begin < start_ms) {
        if (chat_manual_busy()) return PLAY_RESULT_PREEMPTED;
        if (audio_player_generation() != play_gen) return PLAY_RESULT_ERROR;
        if (audio_hardware_get_force_stop_seq() != force_before) break; /* 被硬件强停 */
        if (audio_player_in_running()) { confirmed = true; break; }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (!confirmed) {
        ESP_LOGE(TAG, "start not confirmed within %" PRIu32 " ms", start_ms);
        (void)stop_output_confirmed();
        return PLAY_RESULT_START_FAILED;
    }

    *started_out = true;
    s_lease.started_ack = true;
    send_ack("started", NULL, false);

    const char *expression_name = valid_expression(expression);
#ifdef CONFIG_MOUTH_LAB
    // Only lab tasks skip the initial expression; a manual conversation is unchanged.
    const bool skip_pose = strncmp(s_lease.task_id, "lab-", 4) == 0;
#else
    const bool skip_pose = false;
#endif
    if (!skip_pose && !chat_manual_busy()) {
        ESP_LOGI(TAG, "expression %s for %s", expression_name, s_lease.task_id);
        qmsd_motor_set_expression(expression_name, 5000);
    }

    bool expression_started = false;
    bool speech_restored = false;
    begin = now_ms();
    while (true) {
        if (chat_manual_busy()) return PLAY_RESULT_PREEMPTED;
        if (audio_player_generation() != play_gen) return PLAY_RESULT_ERROR;
        if (audio_hardware_get_error()) return PLAY_RESULT_ERROR;
        if (playback_complete(play_gen)) return PLAY_RESULT_DONE;
        if (now_ms() - begin > max_ms) {
            ESP_LOGE(TAG, "playback timeout after %" PRIu32 " ms", max_ms);
            return PLAY_RESULT_TIMEOUT;
        }
        MotorState motor = qmsd_motor_get_state();
        if (motor == MOTOR_STATE_EXPRESSION) {
            expression_started = true;
        } else if (expression_started && !speech_restored && motor == MOTOR_STATE_IDLE) {
            qmsd_motor_set_state(MOTOR_STATE_PLAYER_ING);
            speech_restored = true;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

static void clear_lease(void) {
    memset(&s_lease, 0, sizeof(s_lease));
}

static void handle_dispatch(const cJSON *root) {
    const cJSON *task_id = cJSON_GetObjectItemCaseSensitive(root, "task_id");
    const cJSON *dispatch_id = cJSON_GetObjectItemCaseSensitive(root, "dispatch_id");
    const cJSON *epoch = cJSON_GetObjectItemCaseSensitive(root, "gateway_epoch");
    const cJSON *generation = cJSON_GetObjectItemCaseSensitive(root, "owner_generation");
    const cJSON *kind = cJSON_GetObjectItemCaseSensitive(root, "kind");
    if (!cJSON_IsString(task_id) || !task_id->valuestring ||
        strlen(task_id->valuestring) >= sizeof(s_lease.task_id)) {
        return;
    }
    clear_lease();
    snprintf(s_lease.task_id, sizeof(s_lease.task_id), "%s", task_id->valuestring);
    if (cJSON_IsString(dispatch_id) && dispatch_id->valuestring) {
        snprintf(s_lease.dispatch_id, sizeof(s_lease.dispatch_id), "%s", dispatch_id->valuestring);
    }
    if (cJSON_IsString(epoch) && epoch->valuestring) {
        snprintf(s_lease.gateway_epoch, sizeof(s_lease.gateway_epoch), "%s", epoch->valuestring);
    }
    snprintf(s_lease.device_boot_id, sizeof(s_lease.device_boot_id), "%s", s_boot_id);
    s_lease.owner_generation = cJSON_IsNumber(generation) ? (uint32_t)generation->valuedouble : 0;
    s_owner_generation = s_lease.owner_generation;

    /* 人工已占用：连音频都不拉，直接以“未起播”证明退回。 */
    if (chat_manual_busy()) {
        ESP_LOGI(TAG, "defer %s: manual busy before start", s_lease.task_id);
        send_ack("deferred", "manual_busy", false);
        clear_lease();
        return;
    }

    bool did_start = false;
    play_result_t result = play_task(root, &did_start);
    const char *kind_name = cJSON_IsString(kind) && kind->valuestring ? kind->valuestring : "COMMENT";
    switch (result) {
        case PLAY_RESULT_DONE:
            send_ack("played", NULL, true);
            ESP_LOGI(TAG, "played %s (%s)", s_lease.task_id, kind_name);
            break;
        case PLAY_RESULT_PREEMPTED:
            if (!did_start) {
                /* 有未起播证明：同一 task/seq 安全退回，不额外消耗生成。 */
                (void)stop_output_confirmed();
                send_ack("deferred", "manual_preempt_before_start", false);
                ESP_LOGI(TAG, "deferred %s: manual preempt before start", s_lease.task_id);
            } else if (stop_output_confirmed()) {
                send_ack("interrupted", "manual_preempt", false);
                ESP_LOGI(TAG, "interrupted %s: manual preempt", s_lease.task_id);
            } else {
                send_ack("failed", "stop_not_confirmed", false);
                ESP_LOGE(TAG, "fault %s: manual preempt but stop unconfirmed", s_lease.task_id);
            }
            break;
        case PLAY_RESULT_START_FAILED:
            send_ack("failed", did_start ? "playback_failed" : "start_not_confirmed", true);
            break;
        case PLAY_RESULT_TIMEOUT:
            /* 先尝试停音；停不下来必须让网关进入不确定态，不能报 played。 */
            send_ack("failed", "playback_timeout", stop_output_confirmed());
            break;
        case PLAY_RESULT_ERROR:
        default:
            send_ack("failed", "playback_error", stop_output_confirmed());
            break;
    }
    clear_lease();
}

/* --------------------------------------------------------------- 主任务 */

/**
 * 心跳独立成任务：主任务在播放期间会阻塞最长 PLAY_MAX_MS，
 * 如果心跳跟着阻塞，网关会把设备判成离线，人工忙时也收不到 MANUAL 状态。
 */
static void state_task(void *arg) {
    (void)arg;
    for (;;) {
        send_state();
        vTaskDelay(pdMS_TO_TICKS(STATE_INTERVAL_MS));
    }
}

static void task(void *arg) {
    (void)arg;
    for (;;) {
        if (chat_manual_busy()) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        /* 设备是“是否允许出声”的最后裁决者，不依赖可能延迟的网关缓存。 */
        if (audio_player_in_running() || qmsd_motor_get_state() == MOTOR_STATE_EXPRESSION) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }

        reply_buf_t reply = {0};
        int status = request("/device/next", NULL, &reply, 3000);
        if (status == 200) {
            cJSON *root = cJSON_Parse(reply.body);
            if (root) {
                handle_dispatch(root);
                cJSON_Delete(root);
            } else {
                ESP_LOGW(TAG, "dispatch payload not JSON");
            }
        } else if (status == 409) {
            ESP_LOGW(TAG, "gateway rejected poll (protocol/device mismatch): %s", reply.body);
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        } else if (status != 204 && status != -1) {
            ESP_LOGW(TAG, "gateway status %d", status);
        }
        vTaskDelay(pdMS_TO_TICKS(status < 0 ? 3000 : 1000));
    }
}

void live_comment_start(void) {
    if (started) return;
    started = true;
    make_boot_id();
    if (xTaskCreate(state_task, "live_state", 3 * 1024, NULL, 4, NULL) != pdPASS) started = false;
    if (started && xTaskCreate(task, "live_comment", 7 * 1024, NULL, 5, NULL) != pdPASS) started = false;
}

#else
void live_comment_start(void) {}
#endif
