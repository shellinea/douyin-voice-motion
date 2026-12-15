#include "factory_test.h"
#include "esp_log.h"
#include "inttypes.h"
#include "audio_hardware.h"
#include "audio_player_user.h"
#include "bat.h"
#include "qmsd_wifi.h"
#include "qmsd_wifi_sta.h"
#define TAG "FACTORY_TEST"
/* 工厂测试运行标志 */
static bool factory_test_running_flag = false;

static EventGroupHandle_t factory_test_event_group = NULL;
#define FACTORY_TEST_EVENT_GROUP_MASK 0x00FFFFFF

void factory_test_running_flag_set(bool flag) {
    factory_test_running_flag = flag;
}

bool factory_test_running_flag_get() {
    return factory_test_running_flag;
}

const char* state_to_string(factory_test_state_t state) {
    switch (state) {
        case BOOT_STATE_FACTORY_TEST_START: return "BOOT_STATE_FACTORY_TEST_START";
        case BOOT_STATE_FACTORY_TEST_MIC_TEST: return "BOOT_STATE_FACTORY_TEST_MIC_TEST";
        case BOOT_STATE_FACTORY_TEST_MIC_TEST_FAIL: return "BOOT_STATE_FACTORY_TEST_MIC_TEST_FAIL";
        case BOOT_STATE_FACTORY_TEST_MIC_TEST_FINISH: return "BOOT_STATE_FACTORY_TEST_MIC_TEST_FINISH";
        case BOOT_STATE_FACTORY_TEST_SPEAKER_TEST: return "BOOT_STATE_FACTORY_TEST_SPEAKER_TEST";
        case BOOT_STATE_FACTORY_TEST_SPEAKER_TEST_FAIL: return "BOOT_STATE_FACTORY_TEST_SPEAKER_TEST_FAIL";
        case BOOT_STATE_FACTORY_TEST_SPEAKER_TEST_FINISH: return "BOOT_STATE_FACTORY_TEST_SPEAKER_TEST_FINISH";
        case BOOT_STATE_FACTORY_TEST_BAT_TEST: return "BOOT_STATE_FACTORY_TEST_BAT_TEST";
        case BOOT_STATE_FACTORY_TEST_BAT_TEST_FAIL: return "BOOT_STATE_FACTORY_TEST_BAT_TEST_FAIL";
        case BOOT_STATE_FACTORY_TEST_BAT_TEST_FINISH: return "BOOT_STATE_FACTORY_TEST_BAT_TEST_FINISH";
        case BOOT_STATE_FACTORY_TEST_END: return "BOOT_STATE_FACTORY_TEST_END";
        default: break;
    }
    return "UNKNOWN";
}

void factory_test_event_group_set(factory_test_state_t state) {
    if (factory_test_event_group == NULL) {
        ESP_LOGE(TAG, "factory_test_event_group is NULL, cannot set event %d", state);
        return;
    }
    EventBits_t bits_before = xEventGroupGetBits(factory_test_event_group);
    xEventGroupSetBits(factory_test_event_group, state);
    EventBits_t bits_after = xEventGroupGetBits(factory_test_event_group);
    ESP_LOGI(TAG, "factory_test_event_group_set: state=%s, bits before=0x%" PRIx32 ", after=0x%" PRIx32, state_to_string(state), bits_before, bits_after);
}

void factory_test_event_group_clear(factory_test_state_t state) {
    xEventGroupClearBits(factory_test_event_group, state);
}

EventBits_t factory_test_event_group_get() {
    return xEventGroupGetBits(factory_test_event_group);
}

void factory_test_init(void) {
    if(factory_test_event_group == NULL) {
        factory_test_event_group = xEventGroupCreate();
        if(factory_test_event_group == NULL) {
            ESP_LOGE(TAG, "Failed to create factory test event group");
            goto factory_test_exit;
        }
    }
    /* 连接wifi */
    wifi_config_t wifi_default = {.sta = {.ssid = "", .password = ""}};
    wifi_config_t* wifi_config = &wifi_default;
    qmsd_wifi_sta_init();
    /* 设置带宽为 HT20（20 MHz）,相比 HT40（40 MHz），HT20 更稳定、兼容性更好，但速度较慢 */
    esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20);
    /* 启用 802.11b/g/n,兼容较老的 AP，但可能无法使用 802.11ac/ax 的性能 */
    esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);
    /* 关闭省电模式（Power Save）,保持 WiFi 常开，延迟更低，但功耗更高 */
    esp_wifi_set_ps(WIFI_PS_NONE);
    // 限制重试次数：认证错误4次，AP未找到5次，其他错误无限重试
    // 注意：ap_not_found_num=5 意味着最多尝试5次，超过后会触发 DISCONNECT 事件
    qmsd_wifi_sta_set_reconnect_times(5, 5, 5);
    while(STA_CONNECTED != qmsd_wifi_sta_connect(wifi_config, WIFI_BW_HT20, portMAX_DELAY)){
        if (qmsd_wifi_sta_wait_connect(0) == STA_CONNECT_FAILED) {
            switch (qmsd_wifi_sta_get_failed_reason()) {
                case WIFI_REASON_AUTH_EXPIRE:
                case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
                case WIFI_REASON_AUTH_FAIL:
                case WIFI_REASON_ASSOC_EXPIRE:
                case WIFI_REASON_HANDSHAKE_TIMEOUT:
                case WIFI_REASON_MIC_FAILURE:
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wifi_sta_auth_failed.mp3", 1);
                    goto factory_test_exit;
                case WIFI_REASON_NO_AP_FOUND:
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wifi_ap_not_found.mp3", 1);
                    goto factory_test_exit;
                default:
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wifi_failed.mp3", 1);
                    goto factory_test_exit;
            }
            qmsd_wifi_sta_clear_connect_status();
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    xEventGroupClearBits(factory_test_event_group, 0x00FFFFFF);
    audio_hardware_factory_test_start();
    xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_MIC_TEST);
    uint32_t factory_test_time = xTaskGetTickCount();
    audio_player_play_url("file://littlefs/factory_test_running.mp3", 1);

    while(xTaskGetTickCount() - factory_test_time < 10000) {
        if(audio_player_in_running() == false) {
            audio_player_play_url("file://littlefs/factory_test_running.mp3", 1);
        }
        EventBits_t event = xEventGroupGetBits(factory_test_event_group);
        // ESP_LOGI(TAG, "factory_test_event_group: %d", event);
        if(event & BOOT_STATE_FACTORY_TEST_MIC_TEST_FINISH) {
            if(audio_hardware_get_factory_test_result()) {
                ESP_LOGI(TAG, "麦克风测试成功");
                ESP_LOGI(TAG, "喇叭测试开始");
                xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_SPEAKER_TEST);
                audio_player_play_url("file://littlefs/test.mp3", 1);
                vTaskDelay(pdMS_TO_TICKS(200));
                while(audio_player_in_running()) {
                    vTaskDelay(pdMS_TO_TICKS(10));
                }
                ESP_LOGI(TAG, "喇叭测试成功");
                xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_SPEAKER_TEST_FINISH);
                xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_BAT_TEST);
                ESP_LOGI(TAG, "电池测试开始");
                if(bat_get_volt_mv() < 3800) {
                    xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_BAT_TEST_FAIL);
                    audio_player_play_url("file://littlefs/factory_test_bat_test_fail.mp3", 1);
                    ESP_LOGE(TAG, "电池测试失败");
                } else {
                    ESP_LOGI(TAG, "电池测试成功");
                    xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_BAT_TEST_FINISH);
                    xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_NET_TEST);
                    ESP_LOGI(TAG, "网络测试开始");
                    if(qmsd_wifi_sta_get_rssi() < -70) {
                        ESP_LOGE(TAG, "网络测试失败");
                        xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_NET_TEST_FAIL);
                        audio_player_play_url("file://littlefs/factory_test_net_test_fail.mp3", 1);
                    } else {
                        ESP_LOGI(TAG, "网络测试成功");
                        xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_NET_TEST_FINISH);
                    }

                    ESP_LOGI(TAG, "生产测试成功");
                    audio_player_play_url("file://littlefs/factory_test_success.mp3", 1);
                    vTaskDelay(pdMS_TO_TICKS(200));
                    while(audio_player_in_running()) {
                        vTaskDelay(pdMS_TO_TICKS(10));
                    }
                    xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_END);
                    goto factory_test_exit;
                }
            } else {    /* 麦克风测试失败 */
                ESP_LOGE(TAG, "麦克风测试失败");
                xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_MIC_TEST_FAIL);
                audio_player_play_url("file://littlefs/factory_test_mic_test_fail.mp3", 1);
                xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_END);
                goto factory_test_exit;
            }
            goto factory_test_exit;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    if(xTaskGetTickCount() - factory_test_time >= 10000) {
        ESP_LOGE(TAG, "生产测试超时");
        xEventGroupSetBits(factory_test_event_group, BOOT_STATE_FACTORY_TEST_END);
        audio_player_play_url("file://littlefs/factory_test_mic_test_fail.mp3", 1);
        vTaskDelay(pdMS_TO_TICKS(200));
        while(audio_player_in_running()) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        goto factory_test_exit;
    }
factory_test_exit:
    vTaskDelay(pdMS_TO_TICKS(200));
    while(audio_player_in_running()) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    /* 删除事件组 */
    if(factory_test_event_group != NULL) {
        vEventGroupDelete(factory_test_event_group);
        factory_test_event_group = NULL;
    }
    ESP_LOGI(TAG, "生产测试结束");
    factory_test_running_flag = false;
}