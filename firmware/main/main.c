#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "string.h"

#include "aiha_http_allinone.h"
#include "aiha_http_common.h"
#include "audio_hardware.h"
#include "audio_player_user.h"
#include "bat.h"
#include "chat_continuous.h"
#include "live_comment.h"
#include "qmsd_board.h"
#include "qmsd_button.h"
#include "qmsd_motor.h"
#include "qmsd_prov_wifi.h"
#include "qmsd_uart_protocol.h"
#include "qmsd_utils.h"
#include "qmsd_wifi.h"
#include "qmsd_wifi_sta.h"
#include "runing_motor.h"
#include "storage_nvs.h"
#include "cias_ota_ver_check.h"

#include "qmsd_ota.h"
#include "http_server_req.h"
#include "esp_wifi.h"
#include "esp_coexist.h"
#include "lets_enrypt.h"

#include "freertos/event_groups.h"
#include "bat.h"
#include "factory_test.h"
#include "welcome_voice_sync.h"

#define TAG "QMSD-MAIN"

static bool g_ecrypt_index = false;
static btn_handle_t btn_0 = NULL;

bool ci1306_is_running = false;

static bool check_d1306_ver_flag = false;   // d1306 ota检查完成标志
static bool check_s3_ver_flag = false;      // s3 ota检查完成标志

static bool __welcome_flag = false;      // 播放 welcome 标志

RTC_NOINIT_ATTR int restart_need_press = 0;


#define WIFI_FAIL_THRESHOLD 5  // 连续失败5次后进入配网模式

void set_restart_need_press(int need_press)
{
    restart_need_press = need_press;
}

void set_d1306_ver_flag(bool flag)
{
    check_d1306_ver_flag = flag;
}
// 启动流程状态机
typedef enum {
    // BOOT_STATE_WAIT_CI1306,        // 等待CI1306启动
    BOOT_STATE_CHECK_S3_VER,       // 检查S3版本
    BOOT_STATE_CHECK_D1306_VER,    // 检查D1306版本
    BOOT_STATE_PLAY_WELCOME,       // 播放欢迎音频
    BOOT_STATE_ENTER_WAKEUP,       // 进入唤醒模式
    BOOT_STATE_NORMAL_RUNNING      // 正常运行
} boot_state_t;


static void handle_console_input_factory_test(const char *line)
{
    // 去掉末尾换行
    char buf[128];
    strncpy(buf, line, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    buf[strcspn(buf, "\r\n")] = '\0';

    // 空行直接返回
    if (buf[0] == '\0')
        return;

    /* ========= 字符串命令 ========= */
    // if (strcmp(buf, "factory") == 0) {
    //     if(factory_test_running_flag_get() == true) {
    //         ESP_LOGI(TAG, "工厂测试正在运行");
    //         return;
    //     }else{
    //         factory_test_running_flag_set(true);
    //         restart_need_press = 0xaa55a55a;
    //     }
    //     return;
    // }
    ESP_LOGI(TAG, "unknown cmd: \"%s\"", buf);
}



void littlefs_init(void) {
    esp_vfs_littlefs_conf_t conf = {
        .base_path = "/littlefs",
        .partition_label = "res",
        .format_if_mount_failed = true,
        .dont_mount = false,
    };
    esp_err_t ret = esp_vfs_littlefs_register(&conf);

    if (ret != ESP_OK) {
        if (ret == ESP_FAIL) {
            ESP_LOGE(TAG, "Failed to mount or format filesystem");
        } else if (ret == ESP_ERR_NOT_FOUND) {
            ESP_LOGE(TAG, "Failed to find LittleFS partition");
        } else {
            ESP_LOGE(TAG, "Failed to initialize LittleFS (%s)", esp_err_to_name(ret));
        }
        return;
    }

    size_t total = 0, used = 0;
    ret = esp_littlefs_info(conf.partition_label, &total, &used);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get LittleFS partition information (%s)", esp_err_to_name(ret));
        esp_littlefs_format(conf.partition_label);
    } else {
        ESP_LOGI(TAG, "Partition size: total: %d, used: %d", total, used);
    }
}

void network_init(void) {
    qmsd_wifi_init();
    qmsd_wifi_sta_init();

    wifi_config_t wifi_default = {.sta = {.ssid = "", .password = ""}};
    wifi_config_t* wifi_cfg = &wifi_default;
    qmsd_wifi_sta_set_reconnect_times(-1, -1, -1);
    qmsd_wifi_sta_connect(wifi_cfg, WIFI_BW_HT40, portMAX_DELAY);
}



void audio_hardware_command_word_detect(uint32_t command_word_id, uint8_t confidence) {
    if (command_word_id == 0x1E47543) {
        storage_nvs_erase_key("wifiCfg");
        restart_need_press = 0xaa55a55a;
        esp_restart();
    }
}


void audio_hardware_d1306_ota_cb(bool is_ota_start) 
{
    if (is_ota_start) {
        ESP_LOGW(TAG, "d1306 ota start");
    } else {
        ESP_LOGI(TAG, "d1306 not ota");
    }
}

void wifi_cfg_via_blufi_task(void* arg) {
    static char* device_name;
    qmsd_wifi_sta_init();
    qmsd_wifi_sta_set_reconnect_times(5, 5, 5);

    if (device_name == NULL) {
        asprintf(&(device_name), "QM-%s", qmsd_get_device_mac_id());
    }

    qmsd_prov_blufi_start(device_name);
    wifi_config_t wifi_config;
    while (qmsd_prov_blufi_get_result(&wifi_config, portMAX_DELAY) != ESP_OK) {
        if (qmsd_wifi_sta_wait_connect(0) == STA_CONNECT_FAILED) {
            switch (qmsd_wifi_sta_get_failed_reason()) {
                case WIFI_REASON_AUTH_EXPIRE:
                case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
                case WIFI_REASON_AUTH_FAIL:
                case WIFI_REASON_ASSOC_EXPIRE:
                case WIFI_REASON_HANDSHAKE_TIMEOUT:
                case WIFI_REASON_MIC_FAILURE:
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wifi_sta_auth_failed.mp3", 1);
                    break;
                case WIFI_REASON_NO_AP_FOUND:
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wifi_ap_not_found.mp3", 1);
                    break;
                default:
                    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wifi_failed.mp3", 1);
                    break;
            }
            qmsd_wifi_sta_clear_connect_status();
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    qmsd_prov_blufi_deinit();


    
    // 将Wifi配置 写入nvs分区
    storage_nvs_write_blob("wifiCfg", &wifi_config, sizeof(wifi_config_t));
    audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wifi_connect.mp3", 1);
    vTaskDelay(pdMS_TO_TICKS(200));
    while (audio_player_in_running()) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    /* 不复位，直接设置标志并继续运行 */
    __welcome_flag = true;  // 设置欢迎标志
    
    // 确保WiFi连接（qmsd_wifi_sta_init 有保护机制，重复调用安全）
    qmsd_wifi_sta_init();
    qmsd_wifi_sta_set_reconnect_times(5, 5, 5);
    qmsd_wifi_sta_connect(&wifi_config, WIFI_BW_HT20, portMAX_DELAY);

    /* 复位 */
    // restart_need_press = 0xaa55a55a;
    // esp_restart();
    // for (;;) {
    //     vTaskDelay(pdMS_TO_TICKS(500));
    // }

}

/* 长按关机 */
void btn_0_cb(btn_handle_t handle, void* user_data) {
    press_event_t event = qmsd_button_get_event(handle);
    ESP_LOGI(TAG, "btn_0_cb: %d", event);
    if (event == BUTTON_LONG_PRESS_START) {
        if (xTaskGetTickCount() < 10000) {  /* 开机10秒内不允许关机 */
            return;
        }
        ESP_LOGW(TAG, "long press start");
        audio_player_play_url("file://littlefs/device_power_off.mp3", 1);
        vTaskDelay(pdMS_TO_TICKS(1500));
        extern bool motor_initialized;
        if(motor_initialized == true) {
            while (audio_player_in_running()) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            /* 锁定电机，禁止电机动作 */
            qmsd_motor_lock();
            qmsd_motor_set_state(MOTOR_STATE_TURN_OFF);
            vTaskDelay(pdMS_TO_TICKS(100));
            while(qmsd_motor_get_state() != MOTOR_STATE_IDLE){
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            ESP_LOGI(TAG, "Motor turn off success");
            ESP_LOGI(TAG, "Power off");
        }
        gpio_hold_dis(BOARD_POWER_EN_PIN);
        gpio_set_level(BOARD_POWER_EN_PIN, 0);
        esp_restart();
    } else if (event == BUTTON_PRESS_UP) {
        ESP_LOGW(TAG, "long press up");
    }
}

void wifi_connected_func(void)
{
    wifi_config_t wifi_default = {.sta = {.ssid = "", .password = ""}};
    // wifi_config_t wifi_default = {.sta = {.ssid = "", .password = ""}};
    wifi_config_t* wifi_config = &wifi_default;

    uint32_t len = sizeof(wifi_config_t);
    //从NVS（非易失性存储）读取 wifi配置
    if (storage_nvs_read_blob("wifiCfg", (void**)&wifi_config, &len) != ESP_OK) {
        audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wifi_not_cfg.mp3", 1);
        wifi_cfg_via_blufi_task(NULL);      //启动蓝牙配网任务
    } else {
        vTaskDelay(pdMS_TO_TICKS(1000));


        __welcome_flag = true;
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
                        break;
                    case WIFI_REASON_NO_AP_FOUND:
                        audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wifi_ap_not_found.mp3", 1);
                        break;
                    default:
                        audio_player_play_url(MP3_URL_FROM_FILE "/littlefs/wifi_failed.mp3", 1);
                        break;
                }
                qmsd_wifi_sta_clear_connect_status();
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}


int ota_status = 0;
uint8_t ota_percent = 0;
bool check_internet_http() 
{
    esp_http_client_config_t config = {
        .url = "http://c3XIPXBase.llm.aiha.cloud",  // 选择一个稳定的地址
        .timeout_ms = 3000,                         // 3s 超时
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    esp_err_t err = esp_http_client_perform(client);
    esp_http_client_cleanup(client);

    return (err == ESP_OK);
}

/**
 * @brief 检查网络连接状态和连通性
 * 
 * @param check_internet 是否检查Internet连通性（较慢）
 * @return true 网络正常，false 网络异常
 */
bool check_network_status(bool check_internet) 
{
    // 1. 首先检查WiFi连接状态
    if (qmsd_wifi_sta_get_status() != STA_CONNECTED) {
        ESP_LOGW(TAG, "WiFi not connected");
        return false;
    }
    
    // 2. 检查是否获取到IP地址
    esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif == NULL) {
        ESP_LOGW(TAG, "Cannot get WiFi netif handle");
        return false;
    }
    
    esp_netif_ip_info_t ip_info;
    if (esp_netif_get_ip_info(netif, &ip_info) != ESP_OK) {
        ESP_LOGW(TAG, "Cannot get IP info");
        return false;
    }
    
    if (ip_info.ip.addr == 0) {
        ESP_LOGW(TAG, "No IP address assigned");
        return false;
    }
    
    ESP_LOGI(TAG, "WiFi connected, IP: " IPSTR, IP2STR(&ip_info.ip));
    
    // 3. 可选：检查Internet连通性
    if (check_internet) {
        if (!check_internet_http()) {
            ESP_LOGW(TAG, "Internet connectivity check failed");
            return false;
        }
        ESP_LOGI(TAG, "Internet connectivity confirmed");
    }
    
    return true;
}

void http_s3_ota_check() 
{
    uint8_t updata_state = 0;
    // 检查网络连接
    if (check_network_status(true) == true) {
        // 检查是否有新版本
        if (ESP_OK == http_req_ota(SOFT_VERSION, "xqrobot")) { 
            ota_status = 1;
            // 通知CI1306 S3开始OTA，进入OTA模式
            audio_hardware_s3_ota_status(1);

            // 通知开始OTA
            audio_player_play_url("file://littlefs/s3_ota_start.mp3", 1);
            vTaskDelay(pdMS_TO_TICKS(4000));
            
            // 开始OTA更新
            if (ota_start(ota_get_info_url()) == ESP_FAIL) {
                ESP_LOGI(TAG, "!!! s3 OTA start failed !!!");
                audio_hardware_s3_ota_status(0);
                check_s3_ver_flag = true;
                return;
            }

            // 监控OTA进度
            while (1) {
                ota_get_status(&ota_percent, &updata_state);
                if (updata_state == 1) {  // 成功
                    if (ota_status != 2) {
                        audio_player_play_url("file://littlefs/s3_ota_success.mp3", 1);
                        vTaskDelay(pdMS_TO_TICKS(4000));
                        ESP_LOGI(TAG, "更新成功 esp_restart");
                        restart_need_press = 0xaa55a55a;
                        esp_restart();
                    }
                    ota_status = 2;
                } else if (updata_state == 2) {  // 失败
                    if (ota_status != 3) {
                        audio_player_play_url("file://littlefs/s3_ota_failed.mp3", 1);
                        vTaskDelay(pdMS_TO_TICKS(4000));
                        ESP_LOGI(TAG, "更新失败 esp_restart");
                        restart_need_press = 0xaa55a55a;
                        esp_restart();
                    }
                    ota_status = 3;
                }
                vTaskDelay(pdMS_TO_TICKS(500));
            }
        }else{
            ESP_LOGI(TAG, "!!! s3 DO NOT OTA !!!");
            audio_hardware_s3_ota_status(0);
            check_s3_ver_flag = true;
        }
        ota_status = -1;
        return;
    }else{
        ESP_LOGI(TAG, "!!! s3 OTA check failed !!!");
        audio_hardware_s3_ota_status(0);
        check_s3_ver_flag = true;
    }
}

void auth_check_func(void) {
    // 授权验证：在音频系统初始化完成后进行，以便验证失败时可以播放语音提示
    g_ecrypt_index = enrypt_qmsd_init();
    if(g_ecrypt_index == false) {
        ESP_LOGE(TAG, "Device authorization failed!");
        // 播放授权失败提示音（如果文件存在）
        audio_player_play_url("file://littlefs/auth_failed.mp3", 1);
        // 等待语音播放完成
        vTaskDelay(pdMS_TO_TICKS(200));
        while (audio_player_in_running()) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        // 阻止系统继续运行
        for(;;) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            ESP_LOGE(TAG, "Unauthorized device - System halted");
        }
    } else {
        ESP_LOGI(TAG, "Device authorization success");
    }
}



static void handle_console_input(const char *line)
{
    // 去掉末尾换行
    char buf[128];
    strncpy(buf, line, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    buf[strcspn(buf, "\r\n")] = '\0';

    // 空行直接返回
    if (buf[0] == '\0')
        return;

    /* ========= 单字符命令 ========= */
    if (buf[1] == '\0') {   // 只有 1 个字符
        char c = buf[0];
        switch (c) {
        case 'm':
            qmsd_debug_heap_print(MALLOC_CAP_INTERNAL, 0);
            qmsd_debug_heap_print(MALLOC_CAP_SPIRAM, 0);
            return;

        case 'd':
            qmsd_debug_task_print(0);
            return;

        case '1':
            return;
        case '2':
            audio_player_play_url("file://littlefs/500hz.mp3", 1);
            return;

        case '3':
            audio_player_play_url("file://littlefs/1000hz.mp3", 1);
            return;

        case '4':
            audio_player_play_url("file://littlefs/2000hz.mp3", 1);
            return;

        case '5':
            audio_player_play_url("file://littlefs/test.mp3", 1);
            return;

        case '8':
            esp_restart();
            return;

        case 'z': {
            extern volatile bool pt_keepalive;
            pt_keepalive = !pt_keepalive;
            ESP_LOGI(TAG, "pt_keepalive: %d", pt_keepalive);
            return;
        }

        default:
            ESP_LOGI(TAG, "unknown char cmd: '%c'", c);
            return;
        }
    }

    /* ========= 字符串命令 ========= */
    if (strcmp(buf, "help") == 0) {
        ESP_LOGI(TAG, "cmds: m d 1~5 z reboot play <hz>");
        return;
    }
    ESP_LOGI(TAG, "unknown cmd: \"%s\"", buf);
}

void btn_init_task(void* arg) {
    while (1) {
        // gpio_pad_select_gpio(BOARD_POWER_WAKEUP_PIN);
        // gpio_set_direction(BOARD_POWER_WAKEUP_PIN, GPIO_MODE_INPUT);
        while (gpio_get_level(BOARD_POWER_WAKEUP_PIN) == 1) {
            ESP_LOGW(TAG, "btn_init_task: button is pressed");
            vTaskDelay(pdMS_TO_TICKS(100));
        }

        ESP_LOGW(TAG, "btn_init_task: start init button");
        qmsd_button_config_t btn_config = QMSD_BUTTON_DEFAULT_CONFIG;
        btn_config.debounce_ticks = 2;
        btn_config.short_ticks = 400 / btn_config.ticks_interval_ms;
        btn_config.long_ticks = 3000 / btn_config.ticks_interval_ms;
        btn_config.update_task.core = 0;
        btn_config.update_task.priority = 13;
        btn_config.update_task.stack = 3 * 1024;
        qmsd_button_init(&btn_config);
        /* 按钮注册回调, 必须延迟10ms等待log系统初始化完成 */
        vTaskDelay(pdMS_TO_TICKS(10));
        btn_0 = qmsd_button_create_gpio(BOARD_POWER_WAKEUP_PIN, 1, NULL);
        qmsd_button_register_cb(btn_0, BUTTON_LONG_PRESS_START, btn_0_cb);
        qmsd_button_register_cb(btn_0, BUTTON_PRESS_UP, btn_0_cb);
        qmsd_button_start(btn_0);
        vTaskDelay(pdMS_TO_TICKS(100));
        ESP_LOGW(TAG, "btn_init_task: button init success");
        break;
    }
    vTaskDelete(NULL);
}

void app_init(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    srand((unsigned int)time(NULL));

    /* 复位CI1306 */
    gpio_pad_select_gpio(BOARD_CI1306_RST_PIN);
    gpio_set_direction(BOARD_CI1306_RST_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(BOARD_CI1306_RST_PIN, 0);
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(BOARD_CI1306_RST_PIN, 1);

    /* D1306电源使能 */
    gpio_pad_select_gpio(BOARD_POWER_EN_PIN);
    gpio_set_direction(BOARD_POWER_EN_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(BOARD_POWER_EN_PIN, 1);
    gpio_hold_en(BOARD_POWER_EN_PIN);

    ESP_LOGI(TAG, "================================================");
    uint8_t mac[8];
    esp_efuse_mac_get_default(mac);
    char mac_str[20];
    sprintf(mac_str, "%02x%02x%02x%02x%02x%02x", MAC2STR(mac));
    ESP_LOGW(TAG, "S3 VoiceBot SOFT_VERSION: [%s]", SOFT_VERSION);
    ESP_LOGW(TAG, "S3 VoiceBot MAC: [%s]", mac_str);
    ESP_LOGI(TAG, "================================================");

    /* 工厂测试按钮 */
    gpio_config_t gpio_cfg = {
        .pin_bit_mask = (1ULL << BOARD_FACTORY_TEST_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,     /* 禁用上拉（硬件已有下拉） */
        .pull_down_en = GPIO_PULLDOWN_DISABLE, /* 禁用下拉（硬件已有 R57 下拉） */
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&gpio_cfg);
    /* 工厂测试按拉低持续200ms，进入工厂测试 */
    uint8_t factory_test_button_count = 0;
    while (gpio_get_level(BOARD_FACTORY_TEST_PIN) == 0) {
        factory_test_button_count++;
        vTaskDelay(pdMS_TO_TICKS(50));
        if (factory_test_button_count >= 4) {
            ESP_LOGI(TAG, "Factory test button pressed");
            if(factory_test_running_flag_get() == true) {
                ESP_LOGI(TAG, "工厂测试正在运行");
                return;
            }else{
                factory_test_running_flag_set(true);
                restart_need_press = 0xaa55a55a;
            }
            break;
        }
    }

    // restart_need_press = 0xaa55a55a;
    if (restart_need_press != 0xaa55a55a) {
        /* 配置 GPIO 12 为输入模式
         * 注意：硬件原理图中已有下拉电阻 R57 (1K)，所以软件不需要再配置下拉
         * 如果软件也配置下拉，可能会与硬件下拉冲突，导致电流过大或电平异常
         */
        gpio_config_t gpio_cfg = {
            .pin_bit_mask = (1ULL << BOARD_POWER_WAKEUP_PIN),
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,     /* 禁用上拉（硬件已有下拉） */
            .pull_down_en = GPIO_PULLDOWN_DISABLE, /* 禁用下拉（硬件已有 R57 下拉） */
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&gpio_cfg);
        
        bool power_on_flag = false;

        vTaskDelay(pdMS_TO_TICKS(200));
        uint32_t start_time = xTaskGetTickCount();
        while (gpio_get_level(BOARD_POWER_WAKEUP_PIN) == 1) {
            if(xTaskGetTickCount() - start_time >= 1000) {  /* 按着按键上电超过1秒，直接开机 */
                restart_need_press = 0xaa55a55a;
                vTaskDelay(pdMS_TO_TICKS(100));
                ESP_LOGI(TAG, "Power on in press");
                // esp_restart();
                power_on_flag = true;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        if(power_on_flag == false) {
            /* 按键按下 */
            ESP_LOGW(TAG, "Power off ING");
            uint32_t press_ticks = xTaskGetTickCount();
            for (;;) {
                if (gpio_get_level(BOARD_POWER_WAKEUP_PIN) == 0) {  /* 未按下:0 按下:1 */
                    press_ticks = xTaskGetTickCount();
                }
                if (xTaskGetTickCount() - press_ticks > 2500) {
                    restart_need_press = 0xaa55a55a;
                    vTaskDelay(pdMS_TO_TICKS(100));
                    ESP_LOGI(TAG, "Power on");
                    // esp_restart();
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(100));
            }
        }
    }
    restart_need_press = 0;

    /* 舵机电源使能 */
    gpio_pad_select_gpio(BOARD_POWER_PWM_PIN);
    gpio_set_direction(BOARD_POWER_PWM_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(BOARD_POWER_PWM_PIN, 1);

    /* 按钮初始化 */
    qmsd_thread_create(btn_init_task, "btn_init_task", 4 * 1024, NULL, 13, NULL, 0, 0);
    ESP_LOGI(TAG, "start motor init");
    qmsd_motor_init();
    // 开机动作，等待动作完整再进行开机
    qmsd_motor_set_state(MOTOR_STATE_TURN_ON);  //空闲状态
    vTaskDelay(pdMS_TO_TICKS(100));
    while (qmsd_motor_get_state() == MOTOR_STATE_TURN_ON) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGI(TAG, "Motor boot success");

    bat_init(BOARD_BAT_PIN, BOARD_BAT_CHG_PIN);    
    storage_nvs_init();
    littlefs_init();
    audio_player_init();
    audio_hardware_init();
#ifdef D1306_TABLE_ONLY
    ESP_LOGW(TAG, "D1306 table probe: automatic OTA disabled");
#endif
    chat_conversation_init();
    
    /* 授权验证 */
    auth_check_func();

    aiha_http_set_production_id("xqrobot");
    audio_hardware_set_command_word_detect_cb(audio_hardware_command_word_detect);
    audio_hardware_set_d1306_ota_cb(audio_hardware_d1306_ota_cb);
    ESP_LOGI(TAG, "Fine qmsd!");

    if(factory_test_running_flag_get() == true) {
        factory_test_init();    // 工厂测试初始化   
        storage_nvs_erase_key("wifiCfg");
        esp_restart();
    }
    wifi_connected_func();

    while (factory_test_running_flag_get() == true) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    // 系统状态机
    static boot_state_t boot_state = BOOT_STATE_CHECK_S3_VER;       // BOOT_STATE_CHECK_S3_VER
    static bool d1306_version_checked = false;
    uint8_t power_low_mask = 0;
    uint8_t charge_full_mask = 0;
    uint8_t charge_valid_mask = 0;


    for (;;) {
        char line[128] = {0};
        if (fgets(line, sizeof(line), stdin)) {
            handle_console_input(line);
        }

        // 启动流程状态机处理
        switch (boot_state) {
            case BOOT_STATE_CHECK_S3_VER:
                // S3版本检查已在wifi_connected_func()中的http_s3_ota_check()完成
#ifdef D1306_TABLE_ONLY
                check_s3_ver_flag = true;
#else
                http_s3_ota_check();
#endif
                
                if (check_s3_ver_flag) {
                    ESP_LOGI(TAG, "S3 version check completed, moving to D1306 version check");
                    boot_state = BOOT_STATE_CHECK_D1306_VER;
                }
                break;
                
            case BOOT_STATE_CHECK_D1306_VER:
#ifdef D1306_TABLE_ONLY
                {
                    extern void audio_hardware_write_get_sys_version(void);
                    static unsigned queries;
                    if (ci1306_is_running && queries < 3) {
                        ++queries;
                        audio_hardware_write_get_sys_version();
                        vTaskDelay(pdMS_TO_TICKS(350));
                    } else if (queries >= 3) {
                        boot_state = BOOT_STATE_PLAY_WELCOME;
                    }
                    break;
                }
#endif
                if(check_network_status(true))  // 网络检测
                {
                    // 检查D1306版本（只检查一次）
                    if (!d1306_version_checked && ci1306_is_running == true) {
                        ESP_LOGI(TAG, "Starting D1306 version check");
                        ESP_LOGW(TAG, "[D1306 is running]");
                        check_version_mismatch_flag();
                        d1306_version_checked = true;
                    }
                    
                    // 等待D1306版本检查完成
                    if (check_d1306_ver_flag) {
                        ESP_LOGI(TAG, "D1306 version check completed, moving to welcome");
                        boot_state = BOOT_STATE_PLAY_WELCOME;
                    }
                }else{
                    ESP_LOGI(TAG, "------ NETWORK ERROR ------");
                    ESP_LOGI(TAG, "D1306 OTA check failed, moving to welcome");
                    check_d1306_ver_flag = true;
                    boot_state = BOOT_STATE_PLAY_WELCOME;
                }
                break;
                
            case BOOT_STATE_PLAY_WELCOME:
                if (check_network_status(true)) {
                    ESP_LOGI(TAG, "Synchronizing offline prompts with the selected AIHA voice");
                    if (welcome_voice_sync_run_task() != ESP_OK) {
                        ESP_LOGW(TAG, "Offline voice sync incomplete; retaining existing prompts");
                    }
                } else {
                    ESP_LOGW(TAG, "Offline voice sync deferred until the next online boot");
                }
                // 播放欢迎音频
                if (__welcome_flag) {
                    ESP_LOGI(TAG, "Playing welcome audio");
                    __welcome_flag = false;
                    audio_player_play_url("file://littlefs/welcome.mp3", 1);
                    vTaskDelay(pdMS_TO_TICKS(500));
                    while (audio_player_in_running()) {
                        vTaskDelay(pdMS_TO_TICKS(10));
                    }
                }
                boot_state = BOOT_STATE_ENTER_WAKEUP;
                break;
                
            case BOOT_STATE_ENTER_WAKEUP:
                // 进入唤醒模式
                chat_set_skip_first_wakeup(1);
                ESP_LOGI(TAG, "Entering wakeup mode");
                audio_hardware_enter_wakeup();
                boot_state = BOOT_STATE_NORMAL_RUNNING;
                break;
                
            case BOOT_STATE_NORMAL_RUNNING:
                // 正常运行状态，进行电量检测等
                live_comment_start();
                break;
        }
#if 1
        // 只有在正常运行状态才进行电量检测
        if (boot_state == BOOT_STATE_NORMAL_RUNNING) {
            // 充电状态管理优化
            if (bat_get_usb_valid()) {
                // USB已插入
                if (bat_in_charge()) {
                    charge_valid_mask = 1;      // 充电中标志 1 充电中 0 充电完成
                } else {
                    // USB插入但不在充电，说明充电完成
                    if (charge_full_mask == 0 && charge_valid_mask == 1) {
                        // 从充电中转为充电完成
                        charge_full_mask = 1;
                        chat_continuous_end();
                        vTaskDelay(pdMS_TO_TICKS(100));
                        audio_player_play_url("file://littlefs/power_full.mp3", 1);
                    }
                    charge_valid_mask = 0;  // 不在充电
                }
            } else {
                // USB拔出，重置充电相关标志
                charge_valid_mask = 0;
                charge_full_mask = 0;
            }

            if (xTaskGetTickCount() > 15000) {
                uint8_t current_percent = bat_get_percent();
                
                // 电量恢复时重置低电量标志
                if (current_percent >= 25) {
                    power_low_mask = 0;  // 电量恢复到25%以上时重置
                }
                
                // 极低电量警告（<10%）
                if (power_low_mask < 2 && current_percent < 10) {
                    power_low_mask = 2;
                    chat_continuous_end();
                    vTaskDelay(pdMS_TO_TICKS(100));
                    audio_player_play_url("file://littlefs/power_need_charge.mp3", 1);
                }
                // 低电量警告（<20%）
                else if (power_low_mask == 0 && current_percent < 20) {
                    power_low_mask = 1;
                    chat_continuous_end();
                    vTaskDelay(pdMS_TO_TICKS(100));
                    audio_player_play_url("file://littlefs/power_low.mp3", 1);
                }
            }
        }
#endif
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}


void app_main(void) {
    // gpio_install_isr_service(ESP_INTR_FLAG_SHARED);
    // qmsd_board_config_t config = QMSD_BOARD_DEFAULT_CONFIG;
    // qmsd_board_init(&config);
    esp_log_level_set("*", ESP_LOG_INFO);

    esp_log_level_set("audio_hardware", ESP_LOG_INFO);
    // esp_log_level_set("UART_Protocol", ESP_LOG_DEBUG);
    // esp_log_level_set("aiha.allinOne", ESP_LOG_DEBUG);
    esp_log_level_set("motor", ESP_LOG_INFO);

    esp_log_level_set("FATFS_STREAM", ESP_LOG_ERROR);
    esp_log_level_set("AUDIO_PIPELINE", ESP_LOG_ERROR);
    esp_log_level_set("AUDIO_ELEMENT", ESP_LOG_ERROR);
    esp_log_level_set("AUDIO_THREAD", ESP_LOG_ERROR);
    esp_log_level_set("BATTERY", ESP_LOG_DEBUG);

    esp_log_level_set("cias_ota_ver_check", ESP_LOG_DEBUG);
    esp_log_level_set("CIAS_OTA", ESP_LOG_INFO);   // 打印CIAS_OTA日志
    esp_log_level_set("cias_ota_protocol", ESP_LOG_DEBUG);   // 打印cias_ota_protocol日志

    static uint32_t sys_init_time = 0;
    sys_init_time = xTaskGetTickCount();
    for (;;) {
        static bool app_init_flag = false;
        if(xTaskGetTickCount() - sys_init_time < 500) {
            char line[128] = {0};
            if (fgets(line, sizeof(line), stdin)) {
                handle_console_input_factory_test(line);
            }
        } else {
            if(app_init_flag == false) {
                app_init();
                app_init_flag = true;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
