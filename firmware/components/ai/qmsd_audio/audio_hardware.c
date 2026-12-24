#include "reply_tag.h"
#include "eye_gaze.h"
#include "mouth_rhythm.h"
#include "doa_focus.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/ringbuf.h"
#include "freertos/task.h"

#include "string.h"

#include "listen_rhythm.h"
#include "audio_hardware.h"
#include "qmsd_board_pin.h"
#include "qmsd_post_file.h"
#include "qmsd_uart_protocol.h"
#include "qmsd_utils.h"
#include "ringbuf.h"

#include "storage_nvs.h"
#include "qmsd_d1306_ota.h"
#include "cias_ota_ver_check.h"
#include "factory_test.h"
#include "qmsd_wifi_sta.h"

#define TAG "audio_hardware"


typedef enum {
    HARDWARE_EVENT_WRITE_RESET = BIT(0),
    HARDWARE_EVENT_WRITE_RESET_DONE = BIT(1),
    HARDWARE_EVENT_WAKEUP = BIT(2),
    HARDWARE_EVENT_VAD_START = BIT(3),
    HARDWARE_EVENT_VAD_END = BIT(4),
    HARDWARE_EVENT_ERROR = BIT(5),
    HARDWARE_EVENT_COMMAND_WORD_DETECT = BIT(6),
    HARDWARE_EVENT_D1306_OTA_START = BIT(7),
    HARDWARE_EVENT_D1306_OTA_END = BIT(8),

} hardware_event_t;

// mp3 播放控制
typedef enum {
    PLAYER_CTRL_IDLE = 0,
    PLAYER_CTRL_START = 1,
    PLAYER_CTRL_WRITE_FINISH = 2,
    PLAYER_CTRL_FORCE_STOP = 3,
} player_ctrl_t;

typedef enum {
    // d130x上报
    CMD_KEEPALIVE = 0x00,  // 500ms 一次或者状态变化时立马上报
    // ESP32发送， 播放控制
    CMD_PLAYER_CTRL = 0x01,  // 1 byte: 0: 无效， 1: MP3开始, 2. MP3结束, 3: 打断播放
    // d130x上报， 录音控制
    CMD_RECORD_CTRL = 0x02,  // 1 byte: 0: 无效， 1: 开始录音，2: 停止录音
    // d130x上报，唤醒后发送角度    完成
    CMD_DOA_REPORT = 0x03,  // 1 byte or little-endian int
    // ESP32发送，音量控制          未完成
    CMD_VOLUME_CTRL = 0x04,  // 1 byte: 音量数值
    // d130x上报， 命令词检测到后发送   完成
    CMD_COMMAND_WORD_DETECT = 0x05,
    // ESP32发送， 播放MP3数据
    CMD_PLAY_MP3_DATA = 0x06,
    // d130x上报，PCM裸数据
    CMD_PCM_DATA = 0x07,
    // d130x上报， 检测到唤醒
    CMD_DETECT_WAKEUP = 0x08,
    // d130x上报， 检测到MP3解码错误
    CMD_MP3_ERROR = 0x09,
    // d130x上报， 喇叭状态变化  1 byte: 0: 空闲    1: 忙碌
    CMD_PLAYER_UPDATE_STATE = 0x0A,
    // d130x上报， 喇叭状态变化  1 byte: 0: 空闲    1: 忙碌
    CMD_PLAYER_STOP = 0x0B,
    // ESP32发送， 进入OTA模式
    CMD_OTA_START = 0x0C,
    // ESP32发送， 获取系统版本
    CMD_SYS_VERSION_GET = 0x0D,
    // d130x上报， 系统版本
    CMD_SYS_VERSION = 0x0E,
    // ESP32发送， 进入唤醒模式
    CMD_ENTER_WAKE_UP = 0x10,
    // ESP32发送， 退出唤醒模式
    CMD_EXIT_WAKE_UP = 0x11,
    // ESP32发送，检查或更新s3版本中
    CMD_OTA_CHECK_OR_START = 0x12,
    // ESP32发送， 设置播放音频时是否上传录音
    CMD_SET_UPLOAD_PLAY_FULL_DUPLEX_ENABLE = 0x13,

    // ESP32发送， 通过voice id播放音频（播放离线语音）    参数：voice id：uint16_t，bool m_flag（是否打断当前播放）
    CMD_PLAYER_FOR_VOICE_ID = 0x14,
    // ESP32发送，通过semantic id播放音频（播放离线语音）  参数：semantic id：uint32_t，bool m_flag（是否打断当前播放）
    CMD_PLAYER_FOR_SEMANTIC_ID = 0x15,
    // ESP32发送，设置 唤醒持续时间                uint16_t
    CMD_WAKE_UP_CONTINUE_TIME = 0x16,
    // ESP32发送，设置是否静音                     uint8_t(1:静音 0：不静音)
    CMD_VOLUME_MUTE_STATE = 0x17,
    // ESP32发送，wifi已连接成功
    CMD_WIFI_CONNECTED = 0x18,
    // ESP32发送，wifi已断开
    CMD_WIFI_DISCONNECTED = 0x19,
    // ESP32发送，云平台连接成功
    CMD_CLOUD_CONNECTED = 0x1A,
    // ESP32发送，vad 最大持续时间                  uint16_t
    CMD_VAD_START_MAX_TIMEOUT = 0x1B,
    // ESP32发送，设置多长时间的 静音 产生vad end   uint8_t：6/15/20/50/80/120
    CMD_VAD_SENSITIVITY_ACTIVATE_LENGTH = 0x1C,
    // ESP32发送，设置vad灵敏度(45-60)              uint8_t
    CMD_VAD_SENSITIVITY = 0x1D,

    // 生产测试相关
    // ESP32发送， 开始生产测试(0x01:开始)                     uint8_t
    CMD_FACTORY_TEST_START = 0x1E,
    // ESP32发送， 设置音频能量阈值                 uint8_t
    CMD_SET_AUDIO_ENG_THRESHOLD = 0x1F,
    // D1306发送， 上报生产测试结果(0x01:通过, 0x02:失败)      uint8_t
    CMD_FACTORY_TEST_ENG_GET = 0x20,
    // D1306发送， 上报音频能量实时值                 uint8_t
    CMD_FACTORY_TEST_REAL_VAL_GET = 0x21,

    CMD_MAX = 0x99,
} d130x_cmd_t;

// keepalive
typedef struct {
    union {
        struct {
            uint8_t wakeup_status : 2;  // 0: 未唤醒， 1: 唤醒， 发送一次清零
            uint8_t vad_status : 2;     // 0: 未检测到， 1: 检测到， 2: 检测中
            uint8_t player_status : 2;  // 0: idle, 1: playing, 喇叭有声音播出时为1，空闲时为0
            uint8_t volume : 8;         // 当前音量
            uint8_t mp3_error : 1;      // MP3 decode error
        };

        uint32_t status;
    };

    uint32_t mp3_buffer_empty_size;  // MP3空闲的缓冲区大小
} __attribute__((packed)) cmd_keepalive_t;

// command word
typedef struct {
    uint32_t command_word_id;  // 命令词 ID
    uint8_t confidence;        // 置信度
} __attribute__((packed)) cmd_command_word_detect_t;

static EventGroupHandle_t hardware_event = NULL;
static ringbuf_handle_t rb_pcm_stream = NULL;
static uint8_t d130x_player_idle = 0;
static volatile bool waiting_for_pose;  // A held payload still counts as queued audio.
static volatile uint32_t force_stop_seq = 0;
static RingbufHandle_t rb_mp3_stream = NULL;
static audio_hardware_command_word_detect_cb_t command_word_detect_cb = NULL;
static uint8_t audio_player_lock = 0;   /* 音频播放锁 */
static uint8_t audio_player_ignore = 0;   /* 音频忽略锁 */

static uint32_t command_word_id = 0;
static uint8_t in_chat = 0;
static audio_hardware_d1306_ota_cb_t d1306_ota_cb = NULL;

static uint8_t factory_test_result = 0;

bool d1306_ota_flag = false;

static void audio_hardware_write_mp3_data(uint8_t* data, uint32_t len) {
    if(!d1306_ota_flag)
        protocol_write_bytes(CMD_PLAY_MP3_DATA, data, len);
}

static void audio_hardware_write_player_ctrl(player_ctrl_t status) {
    if(!d1306_ota_flag)
    {
        // ESP_LOGE(TAG, "--------------------------- write player ctrl: %d", status);
        protocol_write_bytes(CMD_PLAYER_CTRL, (uint8_t*)&status, 1);
    }
}

void audio_hardware_write_volume_ctrl(uint8_t volume) {
    if(!d1306_ota_flag)
        protocol_write_bytes(CMD_VOLUME_CTRL, &volume, 1);
}

//发送获取从机系统版本
void audio_hardware_write_get_sys_version(void) {
  
    ESP_LOGI(TAG, "send audio_hardware_write_get_sys_version");
    protocol_write_bytes(CMD_SYS_VERSION_GET, NULL, 0);

}

//发送进入OTA模式
void audio_hardware_write_enter_ota_mode(void) {
    protocol_write_bytes(CMD_OTA_START, NULL, 0);
}
volatile bool pt_keepalive = true;
void audio_hardware_task(void* arg) {
    int32_t dx130x_mp3_buffer_size = 0;
    uint32_t delay_ticks = pdMS_TO_TICKS(5);

    uint8_t* mp3_frame_data = NULL;
    size_t mp3_frame_size = 0;
    bool mouth_stream_enabled = false, mouth_pcm_active = false;

    rb_pcm_stream = rb_create(200 * 1024, 1);
    if (rb_pcm_stream == NULL) {
        ESP_LOGE(TAG, "Failed to create rb_pcm_stream");
        return;
    }
    int rb_pcm_stream_capacity = rb_get_size(rb_pcm_stream);      // 总容量
    ESP_LOGI(TAG, "rb_pcm_stream created successfully, size=%d", rb_pcm_stream_capacity);
    uint32_t player_start_ticks = 0;
    int8_t mp3_need_start = 0;
    bool discard_held_stream = false;
    uint32_t count = 0;


    while (1) {
        /* 如果pcm_stream_lock 则先不播放音频 */
        if (mp3_frame_data == NULL && audio_player_lock == 0) {
            mp3_frame_data = xRingbufferReceive(rb_mp3_stream, &mp3_frame_size, 0);
        }
        if (mp3_frame_size == 2 && mp3_frame_data[0] == 0xA5 && mp3_frame_data[1] == 0xFA) {
            if (d130x_player_idle == 1) {
                discard_held_stream = false;
                ESP_LOGI(TAG, "mp3 frame start");
                d130x_player_idle = 0;
                player_start_ticks = xTaskGetTickCount();
                // audio_hardware_write_player_ctrl(PLAYER_CTRL_START);
                vRingbufferReturnItem(rb_mp3_stream, mp3_frame_data);
                mp3_frame_data = NULL;
                mp3_frame_size = 0;
                mp3_need_start = 1;
            }
        } else if (mp3_frame_size == 2 && mp3_frame_data[0] == 0xA5 && mp3_frame_data[1] == 0x5A) {
            mouth_rhythm_finish();
            mouth_stream_enabled = mouth_pcm_active = false;
            if (!discard_held_stream && mp3_need_start == 0) {
                    ESP_LOGW(TAG, "FINISH");
                audio_hardware_write_player_ctrl(PLAYER_CTRL_WRITE_FINISH);
                reply_tag_finish();
            } else {
                ESP_LOGW(TAG, "SKIP END");
            }
            vRingbufferReturnItem(rb_mp3_stream, mp3_frame_data);
            mp3_frame_data = NULL;
            mp3_frame_size = 0;
        } else {
            bool can_send = mp3_frame_data && mp3_frame_size > 1 &&
                            (discard_held_stream || dx130x_mp3_buffer_size > mp3_frame_size - 1) &&
                            !(xEventGroupGetBits(hardware_event) & HARDWARE_EVENT_WRITE_RESET);
            // A restart can reuse an unmuted stream without a fresh start marker.
            if (can_send) waiting_for_pose = !discard_held_stream && !audio_player_ignore && !reply_tag_ready();
            if (waiting_for_pose) {
                d130x_player_idle = 0;
                player_start_ticks = xTaskGetTickCount();
            }
            if (can_send && !waiting_for_pose) {
                const size_t payload_size = mp3_frame_size - 1;
                if (discard_held_stream || audio_player_ignore == 1) {   /* 如果音频忽略锁，则丢弃音频数据 */
                    mouth_rhythm_cancel();
                    mouth_pcm_active = false;
                }else{
                    if (mp3_need_start == 1) {
                        ESP_LOGW(TAG, "START");
                        d130x_player_idle = 0;
                        player_start_ticks = xTaskGetTickCount();
                        audio_hardware_write_player_ctrl(PLAYER_CTRL_START);
                        gaze_audio_start();
                        mp3_need_start = 0;
                        mouth_stream_enabled = true;
                    }
                    ESP_LOGV(TAG, "mp3 frame data: %d, count: %" PRIu32, mp3_frame_size, count++);
                    const int64_t dispatch_us = esp_timer_get_time();
                    // Publish jaw targets before the transport can block.
                    if (mouth_stream_enabled && mp3_frame_data[0]) {
                        if (!mouth_pcm_active) {
                            ESP_LOGI(TAG, "mouth_sync: tracking 16 kHz mono S16 PCM");
                            mouth_rhythm_start();
                        }
                        mouth_pcm_active = true;
                        mouth_rhythm_feed(mp3_frame_data + 1, payload_size, dispatch_us);
                    } else if (mouth_pcm_active) {
                        mouth_rhythm_cancel();  /* Unsupported PCM format: keep audio, not jaw. */
                        mouth_pcm_active = false;
                    }
                    audio_hardware_write_mp3_data(mp3_frame_data + 1, payload_size);
                    dx130x_mp3_buffer_size -= payload_size;
                }
                vRingbufferReturnItem(rb_mp3_stream, mp3_frame_data);
                mp3_frame_data = NULL;
                mp3_frame_size = 0;
            }
        }


        uint32_t event_bits = xEventGroupGetBits(hardware_event);
        if (event_bits & HARDWARE_EVENT_WRITE_RESET) {
            if (mp3_frame_data) {
                vRingbufferReturnItem(rb_mp3_stream, mp3_frame_data);
            }
            while (1) {
                mp3_frame_data = xRingbufferReceive(rb_mp3_stream, &mp3_frame_size, 0);
                if (mp3_frame_data == NULL) {
                    break;
                }
                vRingbufferReturnItem(rb_mp3_stream, mp3_frame_data);
            }
            mp3_frame_size = 0;
            mp3_need_start = 1;
            waiting_for_pose = discard_held_stream = false;
            force_stop_seq++;
            ESP_LOGW(TAG, "FORCE STOP (seq=%" PRIu32 ")", force_stop_seq);
            mouth_rhythm_cancel();
            mouth_stream_enabled = mouth_pcm_active = false;
            reply_tag_cancel();
            audio_hardware_write_player_ctrl(PLAYER_CTRL_FORCE_STOP);
            xEventGroupClearBits(hardware_event, HARDWARE_EVENT_WRITE_RESET);
            xEventGroupSetBits(hardware_event, HARDWARE_EVENT_WRITE_RESET_DONE);
        }

        uart_frame_t uart_frame;
        if (protocol_recv_frame(&uart_frame, delay_ticks)) {
            if (uart_frame.cmd == CMD_KEEPALIVE && uart_frame.len == sizeof(cmd_keepalive_t)) {
                cmd_keepalive_t* cmd = (cmd_keepalive_t*)uart_frame.buffer;
                dx130x_mp3_buffer_size = cmd->mp3_buffer_empty_size;

                if (xTaskGetTickCount() - player_start_ticks > pdMS_TO_TICKS(600)) {
                    d130x_player_idle = cmd->player_status == 0 && !waiting_for_pose;
                    if (d130x_player_idle) reply_tag_idle();
                }
                if (cmd->wakeup_status == 1) {
                    in_chat = 1;
                } else {
                    in_chat = 0;
                }
                if(pt_keepalive)
                    ESP_LOGD(TAG, "recv keepalive: %d, %d, %d, %" PRIu32, cmd->vad_status, cmd->wakeup_status, cmd->player_status, cmd->mp3_buffer_empty_size);
                else{
                    ESP_LOGI(TAG, "recv keepalive: %d, %d, %d, %" PRIu32, cmd->vad_status, cmd->wakeup_status, cmd->player_status, cmd->mp3_buffer_empty_size);
                }
            } else if (uart_frame.cmd == CMD_RECORD_CTRL && uart_frame.len > 0) {
                ESP_LOGI(TAG, "recv record ctrl: %d", uart_frame.buffer[0]);
                if(uart_frame.buffer[0] == 1)
                {
                    if (rb_pcm_stream && rb_get_size(rb_pcm_stream) > 0) {
                        rb_reset(rb_pcm_stream);
                        listen_vad(true);
                        doa_vad_start();
                        ESP_LOGW(TAG, "vad start !!!!!!!!!!!!!!!!!");
                        xEventGroupSetBits(hardware_event, HARDWARE_EVENT_VAD_START);
                    } else {
                        ESP_LOGE(TAG, "Cannot reset rb_pcm_stream, ringbuf is invalid");
                    }
                }else if(uart_frame.buffer[0] == 2)
                {
                    listen_vad(false);
                    ESP_LOGW(TAG, "vad end !!!!!!!!!!!!!!!!!");
                    xEventGroupSetBits(hardware_event, HARDWARE_EVENT_VAD_END);
                }
            } else if (uart_frame.cmd == CMD_DOA_REPORT && uart_frame.len > 0) {
                const int angle = doa_decode(uart_frame.buffer, uart_frame.len);
                if (angle >= 0) {
                    doa_report_angle(angle, mouth_stream_enabled && !audio_player_ignore);
                    ESP_LOGI(TAG, "recv doa report: %d", angle);
                }
            } else if (uart_frame.cmd == CMD_PCM_DATA && uart_frame.len > 0) {
                // 如果没有配网，直接丢弃PCM数据，不写入缓冲区
                if (qmsd_wifi_sta_get_status() != STA_CONNECTED) {
                    ESP_LOGV(TAG, "Discard PCM data (WiFi not connected), len: %" PRIu32, uart_frame.len);
                    protocol_free_frame_buffer(&uart_frame);
                    continue;
                }
                
                ESP_LOGV(TAG, "recv pcm data: %" PRIu32, uart_frame.len);
                int available = rb_bytes_available(rb_pcm_stream);   // 当前剩余可写入的字节数
                if (rb_pcm_stream && available > 0) {
                    rb_write(rb_pcm_stream, (char*)uart_frame.buffer, uart_frame.len, 0);
                } else {
                    ESP_LOGE(TAG, "Cannot write to rb_pcm_stream, ringbuf is full, available: %d", available);
                }
            } else if (uart_frame.cmd == CMD_DETECT_WAKEUP) {
                xEventGroupSetBits(hardware_event, HARDWARE_EVENT_WAKEUP);
                ESP_LOGW(TAG, "recv detect wakeup");
            } else if (uart_frame.cmd == CMD_MP3_ERROR) {
                ESP_LOGE(TAG, "recv mp3 error");
                mouth_rhythm_cancel();
                mouth_stream_enabled = mouth_pcm_active = false;
                if (waiting_for_pose) {
                    discard_held_stream = true;
                    waiting_for_pose = false;
                }
                reply_tag_cancel();
                audio_hardware_write_player_ctrl(PLAYER_CTRL_FORCE_STOP);
                xEventGroupSetBits(hardware_event, HARDWARE_EVENT_ERROR);
            } else if (uart_frame.cmd == CMD_COMMAND_WORD_DETECT) {
                cmd_command_word_detect_t* cmd = (cmd_command_word_detect_t*)uart_frame.buffer;
                ESP_LOGI(TAG, "recv cmd: 0x%" PRIX32 ", confidence: %d", cmd->command_word_id, cmd->confidence);
                if (command_word_detect_cb) {
                    command_word_detect_cb(cmd->command_word_id, cmd->confidence);
                }
                command_word_id = cmd->command_word_id;
                xEventGroupSetBits(hardware_event, HARDWARE_EVENT_COMMAND_WORD_DETECT);
            } else if (uart_frame.cmd == CMD_PLAYER_STOP) {     // 1306上传 VAD起来 打断当前播放
                ESP_LOGW(TAG, "CMD_PLAYER_STOP");
                mouth_rhythm_cancel();
                mouth_stream_enabled = mouth_pcm_active = false;
                if (waiting_for_pose) {
                    discard_held_stream = true;
                    waiting_for_pose = false;
                }
                reply_tag_cancel();
                audio_hardware_write_player_ctrl(PLAYER_CTRL_FORCE_STOP);

            } else if (uart_frame.cmd == CMD_FACTORY_TEST_ENG_GET) {
                ESP_LOGW(TAG, "recv factory test eng get: %d", uart_frame.buffer[0]);
                factory_test_result = uart_frame.buffer[0];
                factory_test_event_group_set(BOOT_STATE_FACTORY_TEST_MIC_TEST_FINISH);
                
            } else if (uart_frame.cmd == CMD_FACTORY_TEST_REAL_VAL_GET) {
                ESP_LOGW(TAG, "recv factory test real val get: %d", uart_frame.buffer[0]);
            }
            else if (uart_frame.cmd == CMD_SYS_VERSION && uart_frame.len >= sizeof(partition_table_t)) {
                partition_table_t *partition_table = (partition_table_t *)uart_frame.buffer;
                // 检查版本是否一致
                bool version_mismatch = false;
                version_mismatch = d1306_ota_check(partition_table);

                if (version_mismatch) 
                {
                    // 打开NVS命名空间
                    esp_err_t err = storage_nvs_write_u8("ver_mismatch", D1306_DOA_PENDING);
                    if (err == ESP_OK) 
                    {
                        ESP_LOGI(TAG, "Version mismatch flag saved to NVS");
                        xEventGroupSetBits(hardware_event, HARDWARE_EVENT_D1306_OTA_START);
                    } 
                    else 
                    {
                        ESP_LOGE(TAG, "Error saving to NVS: %s", esp_err_to_name(err));
                    }
                    if (d1306_ota_cb) {
                        d1306_ota_cb(true);
                    }
                }
                else
                {
                    extern void set_d1306_ver_flag(bool flag);
                    extern bool ota_completed_ing;
                    if(ota_completed_ing == false)
                        set_d1306_ver_flag(true);

                    if (d1306_ota_cb) {
                        d1306_ota_cb(false);
                    }
                }
            }
            protocol_free_frame_buffer(&uart_frame);
        }

    }
}

void audio_hardware_init() {
    rb_mp3_stream = xRingbufferCreateWithCaps(500 * 1024, RINGBUF_TYPE_NOSPLIT, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    hardware_event = xEventGroupCreate();
    protocol_init(UART_NUM_1, BOARD_UART_TX_PIN, BOARD_UART_RX_PIN, 2000000);
    qmsd_thread_create(audio_hardware_task, "audio_hardware", 6 * 1024, NULL, 15, NULL, 1, 0);
}

static bool queue_playback_pcm(const char *data, size_t len, bool sync_pcm)
{
    void *item = NULL;
    if (len > 0 && xRingbufferSendAcquire(rb_mp3_stream, &item, len + 1,
                                          pdMS_TO_TICKS(6000)) == pdTRUE) {
        uint8_t *frame = item;
        frame[0] = sync_pcm;
        memcpy(frame + 1, data, len);
        return xRingbufferSendComplete(rb_mp3_stream, item) == pdTRUE;
    }
    return !len;
}

int audio_hardware_data_write(char* data, int len, bool sync_pcm) {
    if (rb_mp3_stream == NULL) {
        ESP_LOGE(TAG, "rb_mp3_stream is NULL");
        return 0;
    }


    if (len <= 0) return len;
    if (!queue_playback_pcm(data, len / 2, sync_pcm)) return -1;
    if (!queue_playback_pcm(data + len / 2, len - len / 2, sync_pcm)) return -1;
    return len;
}

int audio_hardware_data_write_status(uint8_t start, uint8_t stop) {
    uint8_t start_data[2] = {0xA5, 0xFA};
    uint8_t stop_data[2] = {0xA5, 0x5A};
    if (start) {
        xRingbufferSend(rb_mp3_stream, start_data, 2, portMAX_DELAY);
    }
    if (stop) {
        xRingbufferSend(rb_mp3_stream, stop_data, 2, portMAX_DELAY);
    }
    return 1;
}

int audio_hardware_data_read(char* data, int len) {
    if (rb_pcm_stream == NULL) {
        ESP_LOGE(TAG, "rb_pcm_stream is NULL");
        return 0;
    }
    
    // 检查参数有效性
    if (data == NULL || len <= 0) {
        ESP_LOGE(TAG, "Invalid parameters: data=%p, len=%d", data, len);
        return 0;
    }
    
    // 通过获取ringbuf大小来检查其有效性
    int rb_size = rb_get_size(rb_pcm_stream);
    if (rb_size <= 0) {
        ESP_LOGE(TAG, "rb_pcm_stream appears to be corrupted, size=%d", rb_size);
        return 0;
    }

    /* 检查ringbuf 剩余可读取的字节数 */
    int rb_filled = rb_bytes_filled(rb_pcm_stream);
    if (rb_filled <= 0) {
        return 0;
    }else{
        if(rb_filled < len){
            len = rb_filled;
        }
    }
    
    return rb_read(rb_pcm_stream, data, len, pdMS_TO_TICKS(200));
}

int audio_hardware_get_remaining_size() {
    UBaseType_t uxItemsWaiting = 0;
    vRingbufferGetInfo(rb_mp3_stream, NULL, NULL, NULL, NULL, &uxItemsWaiting);
    return waiting_for_pose || uxItemsWaiting > 1 ? 1024 : 0;
}

bool audio_hardware_player_idle_confirmed(void) {
    /* d130x_player_idle 只在起播 600 ms 之后才会根据 keepalive 置 1，
       因此起播前残留的 idle 不会被误用；audio_player_lock 期间硬件被锁，同样不算播完。 */
    return d130x_player_idle == 1 && audio_player_lock == 0;
}

uint32_t audio_hardware_get_force_stop_seq(void) {
    return force_stop_seq;
}

void audio_hardware_write_reset() {
    xEventGroupSetBits(hardware_event, HARDWARE_EVENT_WRITE_RESET);
    xEventGroupWaitBits(hardware_event, HARDWARE_EVENT_WRITE_RESET_DONE, pdTRUE, pdTRUE, portMAX_DELAY);
}

int audio_hardware_get_wakeup() {
    EventBits_t event = xEventGroupWaitBits(hardware_event, HARDWARE_EVENT_WAKEUP, pdTRUE, pdTRUE, 0);
    return (event & HARDWARE_EVENT_WAKEUP) ? 1 : 0;
}

int audio_hardware_get_vad_start() {
    EventBits_t event = xEventGroupWaitBits(hardware_event, HARDWARE_EVENT_VAD_START, pdTRUE, pdTRUE, 0);
    return (event & HARDWARE_EVENT_VAD_START) ? 1 : 0;
}

int audio_hardware_get_command_word_detect() {
    EventBits_t event = xEventGroupWaitBits(hardware_event, HARDWARE_EVENT_COMMAND_WORD_DETECT, pdTRUE, pdTRUE, 0);
    return (event & HARDWARE_EVENT_COMMAND_WORD_DETECT) ? 1 : 0;
}

uint32_t audio_hardware_get_command_word_id() {
    return command_word_id;
}

int audio_hardware_get_d1306_ota_start() {
    EventBits_t event = xEventGroupWaitBits(hardware_event, HARDWARE_EVENT_D1306_OTA_START, pdTRUE, pdTRUE, 0);
    return (event & HARDWARE_EVENT_D1306_OTA_START) ? 1 : 0;
}

int audio_hardware_get_d1306_ota_end() {
    EventBits_t event = xEventGroupWaitBits(hardware_event, HARDWARE_EVENT_D1306_OTA_END, pdTRUE, pdTRUE, 0);
    return (event & HARDWARE_EVENT_D1306_OTA_END) ? 1 : 0;
}


int audio_hardware_get_vad_end() {
    EventBits_t event = xEventGroupWaitBits(hardware_event, HARDWARE_EVENT_VAD_END, pdTRUE, pdTRUE, 0);
    return (event & HARDWARE_EVENT_VAD_END) ? 1 : 0;
}

int audio_hardware_get_error() {
    EventBits_t event = xEventGroupWaitBits(hardware_event, HARDWARE_EVENT_ERROR, pdTRUE, pdTRUE, 0);
    return (event & HARDWARE_EVENT_ERROR) ? 1 : 0;
}

void audio_hardware_set_command_word_detect_cb(audio_hardware_command_word_detect_cb_t cb) {
    command_word_detect_cb = cb;
}

void audio_hardware_set_d1306_ota_cb(audio_hardware_d1306_ota_cb_t cb) 
{
    d1306_ota_cb = cb;
}

void audio_hardware_write_ota_completed(void) 
{
    xEventGroupSetBits(hardware_event, HARDWARE_EVENT_D1306_OTA_END);
}

void audio_hardware_lock_player() {
    audio_player_lock = 1;
}

void audio_hardware_unlock_player() {
    audio_player_lock = 0;
}

int audio_hardware_get_player_lock() {
    return audio_player_lock;
}

void audio_hardware_ignore_player() {
    audio_player_ignore = 1;
    reply_tag_cancel();
}

void audio_hardware_unignore_player() {
    audio_player_ignore = 0;
}

int audio_hardware_get_player_ignore() {
    return audio_player_ignore;
}

void audio_hardware_enter_wakeup() {
    if(!d1306_ota_flag)
    {
        uint8_t enter_wakeup = 0;
        protocol_write_bytes(CMD_ENTER_WAKE_UP, &enter_wakeup, 1);
    }
}

// 设置是否上传播放全双工
void audio_hardware_set_upload_play_full_duplex_enable(uint8_t flag) {
    if(!d1306_ota_flag)
    {
        uint8_t enable = flag;
        protocol_write_bytes(CMD_SET_UPLOAD_PLAY_FULL_DUPLEX_ENABLE, &enable, 1);
    }
}

void audio_hardware_s3_ota_status(uint8_t flag) {
    uint8_t ota_flag = flag;
    protocol_write_bytes(CMD_OTA_CHECK_OR_START, &ota_flag, 1);
}

void audio_hardware_exit_wakeup() {
    if(!d1306_ota_flag)
    {
        uint8_t exit_wakeup = 0;
        protocol_write_bytes(CMD_EXIT_WAKE_UP, &exit_wakeup, 1);
    }
}

void audio_hardware_factory_test_start() {
    if(!d1306_ota_flag)
    {
        ESP_LOGI(TAG, "factory test start");
        audio_hardware_exit_wakeup();
        factory_test_result = 0;
        uint8_t start = 1;
        protocol_write_bytes(CMD_FACTORY_TEST_START, &start, 1);
    }
}

bool audio_hardware_get_factory_test_result() {
    return (factory_test_result == 1) ? true : false;
}

bool audio_hardware_in_chat() {
    return in_chat;
}