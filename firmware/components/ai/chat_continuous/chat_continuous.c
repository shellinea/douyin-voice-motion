#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "string.h"

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"

#include "aiha_audio_http.h"
#include "audio_aac.h"
#include "audio_hardware.h"
#include "audio_player_user.h"
#include "chat_continuous.h"
#include "cmd_match.h"
#include "qmsd_utils.h"
#include "qmsd_wifi.h"
#include "qmsd_wifi_sta.h"

#include "esp_random.h"
#include "qmsd_motor.h"
#include "runing_motor.h"

#define TAG "chat"

#define CHAT_EVENT_SINGLE_CHAT_START (1 << 0)
#define CHAT_EVENT_SINGLE_CHAT_END (1 << 1)
#define CHAT_EVENT_CONTINUOUS_CHAT_START (1 << 2)
#define CHAT_EVENT_CONTINUOUS_CHAT_END BIT(3)
#define CHAT_EVENT_CONTINUOUS_CHAT_ENDING BIT(4)

static void audio_raw_to_aac_task(void* arg);
static void audio_raw_to_aac_start();
static void audio_raw_to_aac_stop();

static EventGroupHandle_t chat_event_group;
static chat_cont_status_t chat_status = CHAT_STATUS_IDLE;
static uint32_t chat_status_update_ticks = 0;
static uint8_t chat_active = 0;          //
static uint32_t user_activity_seq = 0;
static uint8_t chat_continuous = 0;      // 是否连续对话
static uint8_t chat_force_inactive = 0;  // 1：无法唤醒
static uint8_t g_wifi_valid = 0;
static uint8_t skip_first_wakeup = 0;   // 是否跳过第一次唤醒

/* 用一个原子阶段同时表示 busy 和阶段；共享播放器不是人工触发源。 */
enum { MANUAL_IDLE, MANUAL_LISTENING, MANUAL_WAITING, MANUAL_ANSWERING,
       MANUAL_RECOVERING, MANUAL_RESTART_PENDING };
// After a completed utterance, allow the AIHA read timeout plus cleanup margin.
#define MANUAL_FIRST_AUDIO_DEADLINE_MS 25000U
#define MANUAL_RECOVERY_GRACE_MS 30000U
#define MANUAL_HARDWARE_IDLE_WAIT_MS 1500U
static uint32_t g_manual_enter_ms = 0;
static uint32_t g_manual_touch_ms = 0;
static uint8_t g_manual_phase = MANUAL_IDLE;
static portMUX_TYPE g_manual_watchdog_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t g_manual_wait_since_ms = 0;
static uint32_t g_manual_request_since_ms = 0;
static bool g_manual_request_pending = false;
static uint32_t g_manual_recovery_since_ms = 0;

static const char *const MANUAL_PHASE_NAMES[] = {"idle", "listening", "waiting_model", "answering",
                                                "recovering", "restarting"};

static void chat_manual_update_phase(uint8_t phase, uint32_t now, bool fresh_input) {
    portENTER_CRITICAL(&g_manual_watchdog_lock);
    uint8_t previous = __atomic_load_n(&g_manual_phase, __ATOMIC_RELAXED);
    if (previous < MANUAL_RECOVERING) {
        if (phase == MANUAL_WAITING && (previous != MANUAL_WAITING || fresh_input)) {
            g_manual_wait_since_ms = now;
        }
        if (phase == MANUAL_IDLE) g_manual_request_pending = false;
        __atomic_store_n(&g_manual_phase, phase, __ATOMIC_RELEASE);
    }
    portEXIT_CRITICAL(&g_manual_watchdog_lock);
}

// Arm only when an actual recording has been submitted, not on wake or ASR.
static void chat_manual_request_submitted(uint32_t now) {
    portENTER_CRITICAL(&g_manual_watchdog_lock);
    uint8_t phase = __atomic_load_n(&g_manual_phase, __ATOMIC_RELAXED);
    if (phase > MANUAL_IDLE && phase < MANUAL_RECOVERING) {
        g_manual_request_since_ms = now;
        g_manual_request_pending = true;
        g_manual_wait_since_ms = now;
        __atomic_store_n(&g_manual_phase, MANUAL_WAITING, __ATOMIC_RELEASE);
    }
    portEXIT_CRITICAL(&g_manual_watchdog_lock);
}

static void chat_manual_request_observed(allinone_status_t status) {
    if (status != ALLINONE_STATUS_ANSWER_MP3_VALID && status != ALLINONE_STATUS_TTS_FINISH &&
        status != ALLINONE_STATUS_FINISH && status != ALLINONE_STATUS_ERROR) return;
    portENTER_CRITICAL(&g_manual_watchdog_lock);
    g_manual_request_pending = false;
    portEXIT_CRITICAL(&g_manual_watchdog_lock);
}

static bool chat_manual_deadline_locked(uint8_t phase, uint32_t now, uint32_t extra_ms) {
    if (g_manual_request_pending && (phase == MANUAL_WAITING || phase == MANUAL_ANSWERING)) {
        // Shared player activity or text alone is not proof this request returned audio.
        return now - g_manual_request_since_ms >= MANUAL_FIRST_AUDIO_DEADLINE_MS + extra_ms;
    }
    return phase == MANUAL_WAITING && now - g_manual_wait_since_ms >=
        (uint32_t)CONFIG_CHAT_MANUAL_MAX_MS + extra_ms;
}

static bool chat_manual_timeout_due(uint32_t now) {
    portENTER_CRITICAL(&g_manual_watchdog_lock);
    uint8_t phase = __atomic_load_n(&g_manual_phase, __ATOMIC_RELAXED);
    bool due = chat_manual_deadline_locked(phase, now, 0);
    portEXIT_CRITICAL(&g_manual_watchdog_lock);
    return due;
}

static bool chat_manual_claim_timeout(uint32_t now) {
    bool claimed = false;
    portENTER_CRITICAL(&g_manual_watchdog_lock);
    uint8_t phase = __atomic_load_n(&g_manual_phase, __ATOMIC_RELAXED);
    if (chat_manual_deadline_locked(phase, now, 0)) {
        g_manual_recovery_since_ms = now;
        __atomic_store_n(&g_manual_phase, MANUAL_RECOVERING, __ATOMIC_RELEASE);
        claimed = true;
    }
    portEXIT_CRITICAL(&g_manual_watchdog_lock);
    return claimed;
}

// A transport error after partial playback may never signal raw MP3 EOF.
static bool chat_manual_claim_stream_error(uint32_t now) {
    bool claimed = false;
    portENTER_CRITICAL(&g_manual_watchdog_lock);
    uint8_t phase = __atomic_load_n(&g_manual_phase, __ATOMIC_RELAXED);
    if (phase == MANUAL_WAITING || phase == MANUAL_ANSWERING) {
        g_manual_recovery_since_ms = now;
        __atomic_store_n(&g_manual_phase, MANUAL_RECOVERING, __ATOMIC_RELEASE);
        claimed = true;
    }
    portEXIT_CRITICAL(&g_manual_watchdog_lock);
    return claimed;
}

static bool chat_manual_claim_restart(uint32_t now) {
    bool claimed = false;
    portENTER_CRITICAL(&g_manual_watchdog_lock);
    uint8_t phase = __atomic_load_n(&g_manual_phase, __ATOMIC_RELAXED);
    if (chat_manual_deadline_locked(phase, now, MANUAL_RECOVERY_GRACE_MS) ||
        (phase == MANUAL_RECOVERING && now - g_manual_recovery_since_ms >= MANUAL_RECOVERY_GRACE_MS)) {
        __atomic_store_n(&g_manual_phase, MANUAL_RESTART_PENDING, __ATOMIC_RELEASE);
        claimed = true;
    }
    portEXIT_CRITICAL(&g_manual_watchdog_lock);
    return claimed;
}

static bool chat_manual_finish_recovery(void) {
    bool finished = false;
    portENTER_CRITICAL(&g_manual_watchdog_lock);
    if (__atomic_load_n(&g_manual_phase, __ATOMIC_RELAXED) == MANUAL_RECOVERING) {
        g_manual_request_pending = false;
        __atomic_store_n(&g_manual_phase, MANUAL_IDLE, __ATOMIC_RELEASE);
        finished = true;
    }
    portEXIT_CRITICAL(&g_manual_watchdog_lock);
    return finished;
}

uint8_t chat_manual_busy(void) {
    return __atomic_load_n(&g_manual_phase, __ATOMIC_ACQUIRE) != MANUAL_IDLE;
}

const char *chat_manual_phase(void) {
    uint8_t phase = __atomic_load_n(&g_manual_phase, __ATOMIC_ACQUIRE);
    return phase < sizeof(MANUAL_PHASE_NAMES) / sizeof(MANUAL_PHASE_NAMES[0]) ? MANUAL_PHASE_NAMES[phase] : "idle";
}

// 新增：VAD结束后检查唤醒词或命令词的标志
static uint8_t vad_wakeup_detected = 0;
static uint8_t vad_command_detected = 0;
static uint32_t vad_command_word_id = 0;

void chat_set_skip_first_wakeup(uint8_t skip) {
    skip_first_wakeup = skip;
}


/**
 * @brief TTS播放回调函数
 * 
 * @param url TTS音频的URL
 * @param user_data 用户数据指针
 */
void aiha_tts_cb(const char* url, void* user_data) {
    if (__atomic_load_n(&g_manual_phase, __ATOMIC_ACQUIRE) >= MANUAL_RECOVERING) return;
    ESP_LOGI(TAG, "tts url: %s", url);
    audio_player_play_url(url, 1);
}

/**
 * @brief MP3请求回调函数
 * 
 * @param url MP3音频的URL
 * @param new_request 是否为新请求
 * @param status 当前状态
 */
void audio_http_chunk_mp3_cb(const char* url, uint8_t* data, uint32_t data_len, mp3_req_status_t status) {
    static uint8_t raw_mp3_start = 0;
    if (__atomic_load_n(&g_manual_phase, __ATOMIC_ACQUIRE) >= MANUAL_RECOVERING) return;

#ifdef CONFIG_MOUTH_LAB
    // Numeric markers only. Do not log speech, text, URLs or audio payloads.
    if (status == MP3_REQ_NEW_RAW || status == MP3_REQ_FRAME_FINISH || status == MP3_REQ_FINISH) {
        ESP_LOGI("jaw_lab", "manual_raw=%s", status == MP3_REQ_NEW_RAW ? "start" :
                 status == MP3_REQ_FRAME_FINISH ? "segment" : "end");
    }
#endif
    if (status == MP3_REQ_NEW) {
        raw_mp3_start = 0;
        audio_player_stop_speak();
    } else if (status == MP3_REQ_NEW_RAW) {
        audio_player_play_url(MP3_URL_FROM_RAW, 1);
        audio_player_wait_stream_pipeline_running();
        raw_mp3_start = 1;
    }
    if (status == MP3_REQ_FRAME_FINISH) {
        audio_player_raw_mp3_finish_and_restart();
    }

    if (url && url[0]) {
        audio_player_play_url(url, 1);
    }
    if (data_len) {
        audio_player_raw_mp3_write((char*)data, data_len);
    }
    if (status == MP3_REQ_FINISH && raw_mp3_start) {
        audio_player_raw_mp3_write_finish();
    }
}

/**
 * @brief 设置对话系统状态
 * 
 * @param status 要设置的新状态
 * 
 * 更新对话系统状态并记录状态更新时间戳
 * 同时打印状态转换日志用于调试
 */
void chat_cont_set_status(chat_cont_status_t status) {
    static uint32_t last_wait_ticks = 0;
    static chat_cont_status_t last_status = 0xFF;
    if (status == last_status) {
        return;
    }
    uint32_t current_ticks = xTaskGetTickCount();

    if (status == CHAT_STATUS_WAIT_RESPONSE) {
        last_wait_ticks = current_ticks;
    }

    ESP_LOGW(TAG,
             "状态转换: %s -> %s, 状态花费时间: %" PRIu32 " ms, 等待时间: %" PRIu32 " ms",
             last_status == CHAT_STATUS_IDLE                ? "CHAT_STATUS_IDLE"
             : last_status == CHAT_STATUS_WAIT_VAD          ? "CHAT_STATUS_WAIT_VAD"
             : last_status == CHAT_STATUS_IN_VAD            ? "CHAT_STATUS_IN_VAD"
             : last_status == CHAT_STATUS_END_VAD_DELAY     ? "CHAT_STATUS_END_VAD_DELAY"
             : last_status == CHAT_STATUS_WAIT_RESPONSE     ? "CHAT_STATUS_WAIT_RESPONSE"
             : last_status == CHAT_STATUS_IN_RESPONSE       ? "CHAT_STATUS_IN_RESPONSE"
             : last_status == CHAT_STATUS_IN_AUDIO_RESPONSE ? "CHAT_STATUS_IN_AUDIO_RESPONSE"
             : last_status == CHAT_STATUS_RESPONSE_FINISH   ? "CHAT_STATUS_RESPONSE_FINISH"
             : last_status == CHAT_STATUS_IN_TEXT_RESPONSE  ? "CHAT_STATUS_IN_TEXT_RESPONSE"
             : last_status == CHAT_STATUS_IN_MP3_RESPONSE   ? "CHAT_STATUS_IN_MP3_RESPONSE"
                                                            : "UNKNOWN",
             status == CHAT_STATUS_IDLE                ? "CHAT_STATUS_IDLE"
             : status == CHAT_STATUS_WAIT_VAD          ? "CHAT_STATUS_WAIT_VAD"
             : status == CHAT_STATUS_IN_VAD            ? "CHAT_STATUS_IN_VAD"
             : status == CHAT_STATUS_END_VAD_DELAY     ? "CHAT_STATUS_END_VAD_DELAY"
             : status == CHAT_STATUS_WAIT_RESPONSE     ? "CHAT_STATUS_WAIT_RESPONSE"
             : status == CHAT_STATUS_IN_RESPONSE       ? "CHAT_STATUS_IN_RESPONSE"
             : status == CHAT_STATUS_IN_AUDIO_RESPONSE ? "CHAT_STATUS_IN_AUDIO_RESPONSE"
             : status == CHAT_STATUS_RESPONSE_FINISH   ? "CHAT_STATUS_RESPONSE_FINISH"
             : status == CHAT_STATUS_IN_TEXT_RESPONSE  ? "CHAT_STATUS_IN_TEXT_RESPONSE"
             : status == CHAT_STATUS_IN_MP3_RESPONSE   ? "CHAT_STATUS_IN_MP3_RESPONSE"
                                                       : "UNKNOWN",
             pdTICKS_TO_MS(current_ticks - chat_status_update_ticks),
             pdTICKS_TO_MS(current_ticks - last_wait_ticks));

    last_status = status;
    chat_status_update_ticks = current_ticks;
    chat_status = status;
}

void chat_set_inactive() {
    chat_force_inactive = 1;
    chat_manual_update_phase(MANUAL_IDLE, pdTICKS_TO_MS(xTaskGetTickCount()), false);
    aiha_allinone_req_stop_all();
    audio_player_stop_and_wait();
}

chat_cont_status_t chat_cont_get_status() {
    if (chat_event_group != NULL) {
        EventBits_t bits = xEventGroupGetBits(chat_event_group);
        if (bits & (CHAT_EVENT_CONTINUOUS_CHAT_END | CHAT_EVENT_CONTINUOUS_CHAT_ENDING)) {
            return CHAT_STATUS_IDLE;
        } else if (bits & (CHAT_EVENT_SINGLE_CHAT_START | CHAT_EVENT_CONTINUOUS_CHAT_START)) {
            return CHAT_STATUS_WAIT_VAD;
        }
    }
    return chat_status;
}

uint32_t chat_cont_status_keep_ms() {
    return pdTICKS_TO_MS(xTaskGetTickCount() - chat_status_update_ticks);
}

static bool chat_cont_asr_finish_cb(char* asr_result, char* answer) {
    bool ret = cmd_deal_with_string(asr_result, answer, AI_RSP_STRING_SIZE);
    if (ret) {
        ESP_LOGI(TAG, "asr finish, asr_result: %s, answer: %s", asr_result, answer);
    }
    return ret;
}

// 有声音输出 -> MOTOR_STATE_PLAYER_ING
// 无声音输出 -> 非对话 -> 休眠状态
//           -> 对话模式 -> 有表情 -> 做表情
//                      -> 无表情 -> 静默

/* 仅在已接受的唤醒、命令或对话事件中调用；必须早于停止旧音频等阻塞操作。 */
static void chat_manual_begin(bool listening) {
    uint32_t now = pdTICKS_TO_MS(xTaskGetTickCount());
    bool was_busy = chat_manual_busy();
    if (!was_busy) g_manual_enter_ms = now;
    g_manual_touch_ms = now;
    chat_manual_update_phase(listening ? MANUAL_LISTENING : MANUAL_WAITING, now, true);
    __atomic_add_fetch(&user_activity_seq, 1, __ATOMIC_RELAXED);
    if (!was_busy) ESP_LOGI(TAG, "manual busy start: accepted input");
}

/* 播放/模型状态只能延续已开始的人工交互；不能把弹幕或自动题当成人工回答。 */
static void chat_manual_refresh(allinone_status_t status) {
    if (!chat_manual_busy()) return;
    uint32_t now = pdTICKS_TO_MS(xTaskGetTickCount());
    bool output_active = audio_player_output_active();
    bool request_active = status >= ALLINONE_STATUS_RUNNING && status < ALLINONE_STATUS_FINISH;
    if (chat_active == 1 || request_active || output_active) {
        g_manual_touch_ms = now;
        uint8_t phase = output_active || (request_active && status >= ALLINONE_STATUS_ANSWER_MP3_VALID)
                        ? MANUAL_ANSWERING : chat_active == 1 ? MANUAL_LISTENING : MANUAL_WAITING;
        chat_manual_update_phase(phase, now, false);
        return;
    }
    uint32_t held = now - g_manual_enter_ms;
    if (now - g_manual_touch_ms >= (uint32_t)CONFIG_CHAT_MANUAL_SETTLE_MS) {
        chat_manual_update_phase(MANUAL_IDLE, now, false);
        ESP_LOGI(TAG, "manual busy end after %" PRIu32 " ms", held);
    }
}

static void chat_manual_recover_dialogue(aac_data_t **recording) {
    ESP_LOGE(TAG, "recovering manual dialogue; stopping old request before releasing owner");
    chat_active = 0;
    chat_continuous = 0;
    vad_wakeup_detected = 0;
    vad_command_detected = 0;
    vad_command_word_id = 0;
    if (*recording) {
        audio_raw_to_aac_stop();
        audio_aac_read_end(*recording);
        audio_aac_read_deinit(*recording);
        *recording = NULL;
    }
    // Synchronous join: even a worker that had already copied a callback cannot survive the join.
    // If the worker/mutex blocks, the independent watchdog restarts the device instead of faking IDLE.
    aiha_allinone_req_stop_all();
    audio_hardware_exit_wakeup();
    if (audio_player_stop_and_wait_timeout(CONFIG_AUDIO_STOP_TIMEOUT_MS) != ESP_OK) {
        ESP_LOGE(TAG, "manual recovery: local player stop unconfirmed; keeping busy");
        return;
    }
    TickType_t begin = xTaskGetTickCount();
    for (;;) {
        if (!audio_player_output_active() && audio_hardware_player_idle_confirmed()) {
            xEventGroupClearBits(chat_event_group, CHAT_EVENT_SINGLE_CHAT_START | CHAT_EVENT_SINGLE_CHAT_END |
                CHAT_EVENT_CONTINUOUS_CHAT_START | CHAT_EVENT_CONTINUOUS_CHAT_END | CHAT_EVENT_CONTINUOUS_CHAT_ENDING);
            chat_cont_set_status(CHAT_STATUS_IDLE);
            if (chat_manual_finish_recovery()) ESP_LOGI(TAG, "manual timeout recovered; output idle");
            return;
        }
        if (pdTICKS_TO_MS(xTaskGetTickCount() - begin) >= MANUAL_HARDWARE_IDLE_WAIT_MS) break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    ESP_LOGE(TAG, "manual recovery: hardware idle unconfirmed; keeping busy");
}

static void chat_manual_watchdog_task(void *arg) {
    (void)arg;
    for (;;) {
        if (chat_manual_claim_restart(pdTICKS_TO_MS(xTaskGetTickCount()))) {
            ESP_LOGE(TAG, "manual recovery deadline expired; restarting to discard stale dialogue");
            esp_restart();
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

static uint32_t get_wait_expression_time() {
    uint32_t esp_random_value = esp_random() % 100;
    if (esp_random_value <= 25) {
        return 900;
    } else if (esp_random_value <= 50) {
        return 1200;
    } else if (esp_random_value <= 75) {
        return 1500;
    }else if (esp_random_value <= 100) {
        return 1800;
    }
    return 1800;
}
static MotorState motor_state = MOTOR_STATE_IDLE;
static MotorState motor_state_last = MOTOR_STATE_IDLE;

static void chat_change_motor_state(MotorState motor_state) {
    motor_state_last = motor_state;
    if (motor_state != MOTOR_STATE_EXPRESSION) {
        // stop_All_sequence();
        qmsd_motor_set_state(motor_state);
    }
    ESP_LOGW(TAG,
             " motor state: %s",
             motor_state == MOTOR_STATE_EXPRESSION   ? "EXPRESSION"
             : motor_state == MOTOR_STATE_PLAYER_ING ? "PLAYER_ING"
             : motor_state == MOTOR_STATE_SILENT_ING ? "SILENT_ING"
             : motor_state == MOTOR_STATE_SLEEP_ING  ? "SLEEP_ING"
                                                     : "IDLE");
}

/**
 * @brief 对话管理任务
 * 
 * @param arg 任务参数
 * 
 * 主要功能：
 * - 管理对话状态转换
 * - 处理语音数据采集和发送
 * - 控制VAD检测和音频播放
 * - 处理超时和异常情况
 */
static void chat_conversation_task(void* arg) {
    aac_data_t* aac_data = NULL;
    /* 是否播放wifi未连接音频 */
    static bool wifi_not_connected_bool = true;
    // 结束AAC录音，开始请求
    uint8_t recorder_request_ai = 0;

    aiha_allinone_set_asr_finish_cb(chat_cont_asr_finish_cb);
    char expression[256] = {0};
    char xq_action[256] = {0};
    uint8_t xq_action_index = 0;
    char set_silent_mode[256] = {0};
    uint8_t set_silent_mode_index = 0;
    uint32_t expression_start_time = 0;
    uint32_t expression_after_spk = 0;

    while (1) {
        uint32_t esp_random_value = esp_random() % 10;
        static uint32_t wait_expression_time = 2000;
        static bool wait_expression_time_init = false;
        if (!wait_expression_time_init) {
            wait_expression_time_init = true;
        }

        vTaskDelay(pdMS_TO_TICKS(10));

        uint32_t manual_now = pdTICKS_TO_MS(xTaskGetTickCount());
        if (chat_manual_timeout_due(manual_now)) {
            // A response that reached AIHA just before the deadline wins.
            // Do not hold the watchdog lock while sampling the HTTP worker.
            chat_manual_request_observed(aiha_allinone_get_status());
        }
        if (chat_manual_claim_timeout(pdTICKS_TO_MS(xTaskGetTickCount()))) {
            ESP_LOGE(TAG, "manual model wait expired");
            recorder_request_ai = 0;
            expression_after_spk = 0;
            if (expression_start_time) {
                audio_hardware_unlock_player();
                expression_start_time = 0;
            }
            chat_manual_recover_dialogue(&aac_data);
            continue;
        }
        if (__atomic_load_n(&g_manual_phase, __ATOMIC_ACQUIRE) >= MANUAL_RECOVERING) continue;

        /* 在做表情期间，忽略音频播放数据 */
        if (expression_start_time > 0) {
            if (xTaskGetTickCount() - expression_start_time > wait_expression_time) {
                audio_hardware_unlock_player();
                expression_start_time = 0;
                motor_state_last = MOTOR_STATE_EXPRESSION;
            }
            if (qmsd_motor_get_state() != MOTOR_STATE_EXPRESSION) {
                expression_start_time = 0;
                audio_hardware_unlock_player();
                motor_state_last = MOTOR_STATE_EXPRESSION;
                ESP_LOGI(TAG, "unlock pcm");
            }

            // ESP_LOGI(TAG, "qmsd_motor_get_state %d", qmsd_motor_get_state());
        } else if (audio_player_in_running()) { /* 音频播放器在运行 */
            if(audio_hardware_get_player_ignore() == 0) { /* 没有忽略音频播放 */
                motor_state = MOTOR_STATE_PLAYER_ING;
            }
            // ESP_LOGI(TAG, "player running");
        } else { /* 音频播放器不在运行 */
            // ESP_LOGI(TAG, "player not running");
            if (audio_hardware_in_chat() == 0) { /* 不在对话中 */
                expression_after_spk = 0;
                motor_state = qmsd_motor_get_state() == MOTOR_STATE_EXPRESSION
                    ? MOTOR_STATE_EXPRESSION : MOTOR_STATE_SLEEP_ING;
            } else {
                /* 动作消息 */
                if(aiha_allinone_req_get_xq_action(xq_action, &xq_action_index)) {
                    ESP_LOGI(TAG, "xq_action: %s, xq_action_index: %d", xq_action, xq_action_index);
                    /* 动作消息，打断当前播放和请求 */
                    aiha_allinone_req_stop_all_async();
                    audio_player_stop_and_wait();

                    motor_state = MOTOR_STATE_EXPRESSION;
                    switch (xq_action_index) {
                        case 1:
                            qmsd_motor_set_expression("张开嘴巴", 5000);
                            break;
                        case 2:
                            qmsd_motor_set_expression("闭上嘴巴", 5000);
                            break;
                        case 3:
                            qmsd_motor_set_expression("翻个白眼", 5000);
                            break;
                        case 4:
                            qmsd_motor_set_expression("眼睛向上", 5000);
                            break;
                        case 5:
                            qmsd_motor_set_expression("眼睛向下", 5000);
                            break;
                        case 6:
                            qmsd_motor_set_expression("眼睛向左", 5000);
                            break;
                        case 7:
                            qmsd_motor_set_expression("眼睛向右", 5000);
                            break;
                        case 8:
                            qmsd_motor_set_expression("闭上眼睛", 5000);
                            break;
                        case 9:
                            qmsd_motor_set_expression("动一下鼻子", 5000);
                            break;
                        case 10:
                            qmsd_motor_set_expression("动一下眉毛", 5000);
                            break;
                        case 11:
                            qmsd_motor_set_expression("眨一下眼睛", 5000);
                            break;
                        case 12:
                            qmsd_motor_set_expression("Happy", 5000);
                            break;
                        case 13:
                            qmsd_motor_set_expression("Surprised", 5000);
                            break;
                        case 14:
                            qmsd_motor_set_expression("Angry", 5000);
                            break;
                        case 15:
                            qmsd_motor_set_expression("Aggrieved", 5000);
                            break;
                        case 16:
                            qmsd_motor_set_expression("Sleepy", 5000);
                            break;
                        case 17:
                            qmsd_motor_set_expression("Disdain", 5000);
                            break;
                        case 18:
                            qmsd_motor_set_expression("Cute", 5000);
                            break;
                        case 19:
                            qmsd_motor_set_expression("Quirky", 5000);
                            break;
                        case 20:
                            qmsd_motor_set_expression("Confident", 5000);
                            break;
                        default:
                            break;
                    }
                    /* 丢弃掉content中的表情 */
                    aiha_allinone_req_get_expression(expression);
                    wait_expression_time = 5000;  /* 获取表情等待时间 */
                    // ESP_LOGE(TAG, "set xq_action start %s", xq_action);
                    vTaskDelay(pdMS_TO_TICKS(20));
                }
                /* 是否设置静默模式 */
                if (aiha_allinone_req_get_set_silent_mode(set_silent_mode, &set_silent_mode_index)) { 
                    ESP_LOGI(TAG, "set_silent_mode: %s, set_silent_mode_index: %d", set_silent_mode, set_silent_mode_index);
                    if (set_silent_mode_index == 1) { /* 进入静默模式 */
                        /* 切换到说话状态 */
                        chat_change_motor_state(MOTOR_STATE_PLAYER_ING);   
                        vTaskDelay(pdMS_TO_TICKS(100));
                        /* 打断当前播放和请求 */
                        audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/cmd_detect.mp3", 1);
                        vTaskDelay(pdMS_TO_TICKS(20));
                        while (audio_player_in_running()) {
                            vTaskDelay(pdMS_TO_TICKS(10));
                        }
                        audio_hardware_ignore_player(); /* 忽略音频播放 */
                        chat_change_motor_state(MOTOR_STATE_SILENT_ING);   
                    }else{ /* 解除非静默模式 */
                        audio_hardware_unignore_player(); /* 解除音频忽略 */
                        chat_change_motor_state(MOTOR_STATE_PLAYER_ING);   
                        vTaskDelay(pdMS_TO_TICKS(100));

                        /* 打断当前播放和请求 */
                        aiha_allinone_req_stop_all_async();
                        audio_player_stop_and_wait();
                        audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/cmd_detect.mp3", 1);
                    }
                }

                if(audio_hardware_get_player_ignore() == 0) { /* 忽略音频播放和表情 */
                    /* 表情消息 */
                    if (aiha_allinone_req_get_expression(expression)) {
                        wait_expression_time = get_wait_expression_time();  /* 获取表情等待时间 */
                        if (esp_random_value < 6) {
                            motor_state = MOTOR_STATE_EXPRESSION;
                            audio_player_stop_and_wait();
                            qmsd_motor_set_expression(expression, wait_expression_time);
                            ESP_LOGW(TAG, "set expression start %s", expression);
                            vTaskDelay(pdMS_TO_TICKS(20));
                        } else {
                            expression_after_spk = 1;
                        }
                    }
                    
                    if (chat_cont_get_status() >= CHAT_STATUS_RESPONSE_FINISH) {
                        if (expression_after_spk) {
                            expression_after_spk = 0;
                            vTaskDelay(pdMS_TO_TICKS(300));
                            motor_state = MOTOR_STATE_EXPRESSION;
                            audio_player_stop_and_wait();
                            wait_expression_time = get_wait_expression_time();  /* 获取表情等待时间 */
                            qmsd_motor_set_expression(expression, wait_expression_time);
                            ESP_LOGE(TAG, "set expression after spk %s", expression);
                            vTaskDelay(pdMS_TO_TICKS(20));
                        }
                    }
                }    

                if (qmsd_motor_get_state() == MOTOR_STATE_EXPRESSION) {
                    expression_start_time = xTaskGetTickCount();  /* 记录表情开始时间 */
                    audio_hardware_lock_player();
                    ESP_LOGI(TAG, "lock pcm");
                } else {
                    motor_state = MOTOR_STATE_SILENT_ING;
                }
            }
        }

        if (motor_state != motor_state_last) {
            chat_change_motor_state(motor_state);
        }
        

        EventBits_t event = xEventGroupWaitBits(chat_event_group, 0xffff, pdTRUE, pdFALSE, 0);

        if (audio_hardware_get_doa_angle()) {
            extern uint16_t doa_angle;
            extern uint16_t doa_angle_flag;
            doa_angle_flag = 1;
            ESP_LOGI(TAG, "doa angle: %d", doa_angle);
            extern void servo_wise_action(uint16_t target_angle);
            // 15 30 45  60 75   90 105  120 135  150 165 180
            if (doa_angle <= 45) {
                servo_wise_action(2100);
            } else if (doa_angle > 45 && doa_angle < 90) {
                servo_wise_action(1800);
            } else if (doa_angle >= 90 && doa_angle <= 105) {
                servo_wise_action(1500);
            } else if (doa_angle > 105 && doa_angle <= 135) {
                servo_wise_action(1050);
            } else if (doa_angle > 135 && doa_angle <= 180) {
                servo_wise_action(700);
            }
        }

        // 处理d1306 ota start
        if (audio_hardware_get_d1306_ota_start()) {
            aiha_allinone_req_stop_all_async();
            audio_player_stop_and_wait();
            ESP_LOGI(TAG, "d1306 ota");
            // 播放OTA开始音频
            audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/d1306_ota_start.mp3", 1);
            vTaskDelay(pdMS_TO_TICKS(100));
            while (audio_player_in_running()) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            // 播放完成后，重启
            ESP_LOGI(TAG, "esp_restart");
            extern void set_restart_need_press(int need_press);
            set_restart_need_press(0xaa55a55a);
            esp_restart();
        }

        // 处理d1306 ota end
        if (audio_hardware_get_d1306_ota_end()) {
            ESP_LOGI(TAG, "d1306 ota end");
            // 播放OTA完成音频
            audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/d1306_ota_end.mp3", 1);
            vTaskDelay(pdMS_TO_TICKS(20));
            while (audio_player_in_running()) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            extern void set_d1306_ver_flag(bool flag);
            extern bool ota_completed_ing;
            set_d1306_ver_flag(true);
            ota_completed_ing = false;
        }

        // 在VAD期间记录唤醒词和命令词检测
        if (chat_active == 1) {
            if (audio_hardware_get_wakeup()) {
                if (!skip_first_wakeup) {
                    chat_manual_begin(true);
                    vad_wakeup_detected = 1;
                    ESP_LOGI(TAG, "wakeup detected during VAD");
                } else {
                    skip_first_wakeup = 0;
                }
                wifi_not_connected_bool = false;
            }

            if (audio_hardware_get_command_word_detect()) {
                chat_manual_begin(true);
                vad_command_detected = 1;
                vad_command_word_id = audio_hardware_get_command_word_id();
                ESP_LOGI(TAG, "command word detected during VAD: %" PRIx32, vad_command_word_id);
                wifi_not_connected_bool = false;
            }
        } else {
            // 非VAD期间，立即处理唤醒词（用户可能在任何时候说唤醒词）
            if (audio_hardware_get_wakeup()) {
                if (!skip_first_wakeup) {
                    chat_manual_begin(false);
                    ESP_LOGI(TAG, "wakeup detected outside VAD - immediate processing");
                    // 打断当前播放和请求
                    aiha_allinone_req_stop_all_async();
                    audio_player_stop_and_wait();
                    if(audio_hardware_get_player_ignore() == 1) {
                        /* 解除音频忽略锁 */
                        audio_hardware_unignore_player();
                        chat_change_motor_state(MOTOR_STATE_PLAYER_ING);   
                        vTaskDelay(pdMS_TO_TICKS(100));
                    }
                    // 只播放唤醒音效，不执行功能响应
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wakeup.mp3", 1);
                } else {
                    skip_first_wakeup = 0;
                }
                wifi_not_connected_bool = false;
            }

            // 非VAD期间，立即处理命令词
            if (audio_hardware_get_command_word_detect()) {
                chat_manual_begin(false);
                uint32_t immediate_command_word_id = audio_hardware_get_command_word_id();
                ESP_LOGI(TAG, "command word detected outside VAD - immediate processing: %" PRIx32, immediate_command_word_id);
                // 打断当前播放和请求
                aiha_allinone_req_stop_all_async();
                audio_player_stop_and_wait();

                if (immediate_command_word_id == 0x0009 || immediate_command_word_id == 0) {
                    // 退出唤醒命令，播放退出音效
                    audio_hardware_exit_wakeup();
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/chat_end.mp3", 1);
                } else {
                    // 其他命令词，只播放检测音效，不执行实际功能
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/cmd_detect.mp3", 1);
                }
                wifi_not_connected_bool = false;
            }
        }


        if (audio_hardware_get_vad_start()) {
            if (qmsd_wifi_sta_get_status() == STA_CONNECTED) {
                event |= CHAT_EVENT_SINGLE_CHAT_START;
            }
        }

        if (audio_hardware_get_vad_end()) {
            if (qmsd_wifi_sta_get_status() == STA_CONNECTED) {
                event |= CHAT_EVENT_SINGLE_CHAT_END;
            } else {
                ESP_LOGV(TAG, "vad end, but wifi not connected");
                if(wifi_not_connected_bool) {
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wifi_not_connected.mp3", 1);
                }
                wifi_not_connected_bool = true;
            }
        }


        // 结束优先级比开始要高
        if (event & CHAT_EVENT_SINGLE_CHAT_END) {
            if (chat_active == 0) {
                ESP_LOGE(TAG, "single chat end, but chat_active is 0");
                continue;
            }
            expression_after_spk = 0;
            chat_continuous = 0;
            recorder_request_ai = 1;
            ESP_LOGI(TAG, "single chat end");

            // VAD结束后检查唤醒词或命令词
            if (vad_wakeup_detected) {
                ESP_LOGI(TAG, "Processing wakeup detected after VAD end");
                // 打断当前播放和请求
                aiha_allinone_req_stop_all_async();
                audio_player_stop_and_wait();
                if(audio_hardware_get_player_ignore() == 1) {
                    /* 解除音频忽略锁 */
                    audio_hardware_unignore_player();
                    chat_change_motor_state(MOTOR_STATE_PLAYER_ING);   
                    vTaskDelay(pdMS_TO_TICKS(100));
                }
                // 只播放唤醒音效，不执行功能响应
                audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wakeup.mp3", 1);
                // 重置标志和状态
                vad_wakeup_detected = 0;
                chat_active = 0;
                recorder_request_ai = 0;
            } else if (vad_command_detected) {
                ESP_LOGI(TAG, "Processing command word detected after VAD end: %" PRIx32, vad_command_word_id);
                // 打断当前播放和请求
                aiha_allinone_req_stop_all_async();
                audio_player_stop_and_wait();

                if (vad_command_word_id == 0x0009 || vad_command_word_id == 0) {
                    // 退出唤醒命令，播放退出音效
                    audio_hardware_exit_wakeup();
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/chat_end.mp3", 1);
                } else {
                    // 其他命令词，只播放检测音效，不执行实际功能
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/cmd_detect.mp3", 1);
                }

                // 重置标志和状态
                vad_command_detected = 0;
                vad_command_word_id = 0;
                chat_active = 0;
                recorder_request_ai = 0;
            }
        } else if (event & CHAT_EVENT_CONTINUOUS_CHAT_END) {
            xEventGroupSetBits(chat_event_group, CHAT_EVENT_CONTINUOUS_CHAT_ENDING);
            ESP_LOGI(TAG, "continuous chat end");
            chat_active = 0;
            chat_continuous = 0;
            aiha_allinone_req_stop_all_async();
            audio_player_stop_and_wait();
            expression_after_spk = 0;
        } else if (event & CHAT_EVENT_CONTINUOUS_CHAT_START) {
            ESP_LOGI(TAG, "continuous chat start");
            chat_manual_begin(true);
            chat_active = 1;
            chat_continuous = 1;
            audio_player_stop_and_wait();
            expression_after_spk = 0;
        } else if (event & CHAT_EVENT_SINGLE_CHAT_START) {
            ESP_LOGI(TAG, "single chat start");
            chat_manual_begin(true);
            chat_continuous = 0;
            chat_active = 1;
            aiha_allinone_req_stop_all_async();
            audio_player_stop_and_wait();
            expression_after_spk = 0;
        }

        if (chat_active == 1 && aac_data == NULL) {
            audio_player_stop_and_wait();
            aac_data = audio_aac_read_start();
            audio_raw_to_aac_start();
            aiha_allinone_req_new(1);
        }

        // 获取当前allinone状态
        allinone_status_t allinone_status = aiha_allinone_get_status();
        chat_manual_request_observed(allinone_status);
        // An incomplete response can leave the raw player open forever.
        // Join and confirm actual stop using the existing recovery path.
        if (allinone_status == ALLINONE_STATUS_ERROR && !chat_active &&
            audio_player_in_running() &&
            chat_manual_claim_stream_error(pdTICKS_TO_MS(xTaskGetTickCount()))) {
            ESP_LOGE(TAG, "manual audio stream failed before stop");
            recorder_request_ai = 0;
            expression_after_spk = 0;
            if (expression_start_time) {
                audio_hardware_unlock_player();
                expression_start_time = 0;
            }
            chat_manual_recover_dialogue(&aac_data);
            continue;
        }
        // 处理请求完成或错误状态
        if (chat_cont_get_status() != CHAT_STATUS_RESPONSE_FINISH && (allinone_status == ALLINONE_STATUS_FINISH || allinone_status == ALLINONE_STATUS_ERROR)) {
            if (audio_player_in_running()) {
                chat_cont_set_status(CHAT_STATUS_IN_AUDIO_RESPONSE);
            } else {
                if (allinone_status == ALLINONE_STATUS_ERROR && aiha_allinone_get_error_code() == ALLINONE_ERROR_CODE_HTTP_ERROR) {
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/chat_failed.mp3", 1);
                }
                chat_cont_set_status(CHAT_STATUS_RESPONSE_FINISH);
                aiha_allinone_req_stop_all_async();
                audio_player_stop_and_wait();
            }
        } else if (allinone_status == ALLINONE_STATUS_NOT_START) {
            chat_cont_set_status(CHAT_STATUS_IDLE);
        } else if (allinone_status == ALLINONE_STATUS_RUNNING && chat_cont_get_status() != CHAT_STATUS_IN_VAD) {  // 在运行请求，但是还没发送完音频
            chat_cont_set_status(CHAT_STATUS_WAIT_VAD);
        } else if (allinone_status == ALLINONE_STATUS_AUDIO_START) {  // http 请求开始发送音频
            chat_cont_set_status(CHAT_STATUS_IN_VAD);
        } else if (allinone_status == ALLINONE_STATUS_AUDIO_FINISH) {  // http 发送完音频，还没收到消息
            chat_cont_set_status(CHAT_STATUS_WAIT_RESPONSE);
        } else if (allinone_status == ALLINONE_STATUS_ASR_FINISH) {  // 收到ASR完成
            chat_cont_set_status(CHAT_STATUS_IN_RESPONSE);
        } else if (allinone_status == ALLINONE_STATUS_ANSWER_TEXT_VALID) {  // 收到文本消息
            chat_cont_set_status(CHAT_STATUS_IN_TEXT_RESPONSE);
        } else if (allinone_status >= ALLINONE_STATUS_ANSWER_MP3_VALID && allinone_status < ALLINONE_STATUS_FINISH) {  // 收到消息，进入流传递, 但是没完成
            chat_cont_status_t current_status = chat_cont_get_status();

            // 根据当前状态和音频播放状态进行状态转换
            switch (current_status) {
                case CHAT_STATUS_WAIT_RESPONSE: {
                    chat_cont_set_status(CHAT_STATUS_IN_RESPONSE);
                    break;
                }
                case CHAT_STATUS_IN_RESPONSE:
                case CHAT_STATUS_IN_TEXT_RESPONSE: {
                    chat_cont_set_status(CHAT_STATUS_IN_MP3_RESPONSE);
                    break;
                }

                case CHAT_STATUS_IN_AUDIO_RESPONSE:
                case CHAT_STATUS_IN_MP3_RESPONSE: {
                    if (audio_player_in_running()) {
                        chat_cont_set_status(CHAT_STATUS_IN_AUDIO_RESPONSE);
                    }
                    break;
                }

                default:
                    chat_cont_set_status(CHAT_STATUS_WAIT_RESPONSE);
                    break;
            }
        }

        chat_manual_refresh(allinone_status);

        if (aac_data == NULL) {
            continue;
        }

        if (aiha_allinone_is_empty()) {
            aiha_allinone_req_new(1);
        }

        uint8_t* aac_data_buffer = NULL;
        size_t aac_data_len = 0;
        aac_data_buffer = xRingbufferReceive(aac_data->rb, &aac_data_len, 0);
        if (aac_data_buffer != NULL) {
            aiha_allinone_req_write_audio_data(aac_data_buffer, aac_data_len, 0);
            vRingbufferReturnItem(aac_data->rb, aac_data_buffer);
        }

        if (recorder_request_ai) {
            ESP_LOGI(TAG, "ai request enable");
            audio_raw_to_aac_stop();
            audio_aac_read_end(aac_data);
            while (aac_data_buffer) {
                aac_data_buffer = xRingbufferReceive(aac_data->rb, &aac_data_len, 0);
                if (aac_data_buffer != NULL) {
                    aiha_allinone_req_write_audio_data(aac_data_buffer, aac_data_len, 0);
                    vRingbufferReturnItem(aac_data->rb, aac_data_buffer);
                }
            }
            audio_aac_read_deinit(aac_data);
            // audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/vad_end.mp3", 1);
            aac_data = NULL;
            recorder_request_ai = 0;
            chat_manual_request_submitted(pdTICKS_TO_MS(xTaskGetTickCount()));
            aiha_allinone_req_write_audio_finish();

            if (chat_continuous == 0) {
                chat_active = 0;
            }
        }
    }
}

void chat_conversation_init() {
    chat_event_group = xEventGroupCreate();
    aiha_allinone_req_init();
    aiha_request_tts_set_cb(aiha_tts_cb);
    aiha_allinone_set_mp3_cb(audio_http_chunk_mp3_cb);

    xTaskCreate(chat_conversation_task, "chat_task", 5 * 1024, NULL, 9, NULL);
    if (xTaskCreate(chat_manual_watchdog_task, "manual_wd", 3 * 1024, NULL, 6, NULL) != pdPASS) {
        ESP_LOGE(TAG, "manual watchdog task creation failed");
    }
}

void chat_single_start() {
    xEventGroupSetBits(chat_event_group, CHAT_EVENT_SINGLE_CHAT_START);
}

void chat_single_end() {
    xEventGroupSetBits(chat_event_group, CHAT_EVENT_SINGLE_CHAT_END);
}

void chat_continuous_start() {
    xEventGroupSetBits(chat_event_group, CHAT_EVENT_CONTINUOUS_CHAT_START);
}

void chat_continuous_end() {
    xEventGroupSetBits(chat_event_group, CHAT_EVENT_CONTINUOUS_CHAT_END);
}

uint8_t chat_is_active() {
    return chat_active;
}

uint32_t chat_user_activity_seq(void) {
    return __atomic_load_n(&user_activity_seq, __ATOMIC_RELAXED);
}

uint8_t chat_is_continuous() {
    return chat_continuous;
}

void chat_set_wifi_valid(uint8_t valid) {
    g_wifi_valid = valid;
}

static volatile uint8_t raw_to_aac_task_run = 0;

static void audio_raw_to_aac_task(void* arg) {
    uint32_t data_len = 16000 * 2 * 20 / 1000;
    uint8_t data[data_len];
    while (raw_to_aac_task_run == 1) {
        int len = audio_hardware_data_read((char*)data, data_len);
        if (len > 0) {
            audio_aac_raw_data_in(data, len);
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    raw_to_aac_task_run = 2;
    vTaskDelete(NULL);
}

static void audio_raw_to_aac_start() {
    if (raw_to_aac_task_run == 1) {
        return;
    }
    raw_to_aac_task_run = 1;
    xTaskCreate(audio_raw_to_aac_task, "raw2aac", 4 * 1024, NULL, 5, NULL);
}

static void audio_raw_to_aac_stop() {
    if (raw_to_aac_task_run != 1) {
        return;
    }
    raw_to_aac_task_run = 0;
    TickType_t start_tick = xTaskGetTickCount();
    while (raw_to_aac_task_run != 2) {
        vTaskDelay(pdMS_TO_TICKS(1));
        if ((xTaskGetTickCount() - start_tick) > pdMS_TO_TICKS(5000)) {
            ESP_LOGW(TAG, "audio_raw_to_aac_task stop timeout");
        }
    }
}
