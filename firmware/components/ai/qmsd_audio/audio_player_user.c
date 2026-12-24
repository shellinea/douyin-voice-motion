#include "reply_tag.h"
#include "esp_audio.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "filter_resample.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "audio_hardware.h"
#include "audio_pipeline.h"
#include "audio_player_user.h"
// #include "board_def.h"
#include "fatfs_stream.h"
#include "http_stream.h"
#include "i2s_stream.h"
#include "mp3_decoder.h"
#include "pcm_decoder.h"
#include "qmsd_utils.h"
#include "raw_stream.h"
#include "ringbuf.h"
#include "string.h"

#define TAG "audio.mp3"

#define MP3_SAMPLE_RATE 16000

typedef enum {
    AUDIO_PLAYER_EVENT_NONE = BIT(0),
    AUDIO_PLAYER_EVENT_IDLE = BIT(1),
    AUDIO_PLAYER_EVENT_RUNNING = BIT(2),
    AUDIO_PLAYER_EVENT_PIPELINE_RUNNING = BIT(3),
    AUDIO_PLAYER_EVENT_PIPELINE_IDLE = BIT(4),
    AUDIO_PLAYER_EVENT_NEED_STOP = BIT(5),
    AUDIO_PLAYER_EVENT_USER_EXIT = BIT(6),
    AUDIO_PLAYER_EVENT_UPDATE = BIT(10),
} audio_player_event_t;

/**
 * @brief MP3流结构体定义
 */
typedef struct _mp3_stream_t {
    uint8_t init;                               // 初始化标志
    audio_pipeline_handle_t pipeline;           // 音频管道句柄
    audio_element_handle_t mp3_decode;          // MP3解码器句柄
    audio_element_handle_t http_stream_reader;  // HTTP流读取器句柄
    audio_element_handle_t raw_stream_writer;   // 原始流写入器句柄
} mp3_stream_t;

static mp3_stream_t* g_stream = NULL;                   // 全局MP3流指针
static SemaphoreHandle_t g_mutex = NULL;                // 全局互斥锁
static audio_output_ctrl_t g_audio_output_ctrl = NULL;  // 全局音频输出控制回调

static QueueHandle_t g_mp3_url_queue = NULL;
static EventGroupHandle_t g_audio_player_group = NULL;

/* 播放代次与强制停止计数：上层用它判断“旧回调/旧 ACK 是否已经过期”。 */
static volatile uint32_t g_play_generation = 0;
static volatile uint32_t g_force_stop_count = 0;

int audio_player_get_remaining_size() {
    return audio_hardware_get_remaining_size();
}

/**
 * @brief 创建MP3流的通用函数
 * @param stream_reader 流读取器句柄
 * @param stream MP3流结构体指针
 * @param write_cb 写入回调函数
 * @param reader_tag 读取器标签
 * @return ESP_OK 成功，其他值表示错误
 */
static esp_err_t create_mp3_stream_common(audio_element_handle_t stream_reader, mp3_stream_t* stream, stream_func write_cb, const char* reader_tag) {
    if (!stream || !stream_reader) {
        return ESP_ERR_INVALID_ARG;
    }

    // 1. 创建 Pipeline 并立即赋值
    audio_pipeline_cfg_t pipeline_cfg = DEFAULT_AUDIO_PIPELINE_CONFIG();
    stream->pipeline = audio_pipeline_init(&pipeline_cfg);
    if (stream->pipeline == NULL) {
        return ESP_ERR_NO_MEM; // 无法创建pipeline，直接返回
    }

    // 2. 注册 Stream Reader，如果失败则清理
    if (audio_pipeline_register(stream->pipeline, stream_reader, reader_tag) != ESP_OK) {
        audio_pipeline_deinit(stream->pipeline);
        stream->pipeline = NULL;
        return ESP_FAIL;
    }

    // 3. 创建 MP3 解码器并立即赋值
    mp3_decoder_cfg_t mp3_cfg = DEFAULT_MP3_DECODER_CONFIG();
    mp3_cfg.task_prio = 8;
    mp3_cfg.task_core = 0;
    stream->mp3_decode = mp3_decoder_init(&mp3_cfg);
    if (stream->mp3_decode == NULL) {
        audio_pipeline_deinit(stream->pipeline); // 清理已注册的stream_reader和pipeline
        stream->pipeline = NULL;
        return ESP_ERR_NO_MEM;
    }
    
    // 4. 注册 MP3 解码器，如果失败则清理所有
    audio_element_set_input_timeout(stream->mp3_decode, 10 * 1000);
    if (audio_pipeline_register(stream->pipeline, stream->mp3_decode, "mp3") != ESP_OK) {
        // Pipeline的deinit不会清理未注册成功的元素，需手动清理
        audio_element_deinit(stream->mp3_decode);
        stream->mp3_decode = NULL;
        audio_pipeline_deinit(stream->pipeline);
        stream->pipeline = NULL;
        return ESP_FAIL;
    }

    // 5. 链接管线元素
    const char* link_tag[4] = {reader_tag, "mp3"};
    uint8_t linked_num = 2;

#if (MP3_SAMPLE_RATE != (16000))
    audio_element_handle_t filter = NULL;
    rsp_filter_cfg_t rsp_cfg = DEFAULT_RESAMPLE_FILTER_CONFIG();
    rsp_cfg.src_rate = MP3_SAMPLE_RATE;
    rsp_cfg.dest_rate = 16000;
    rsp_cfg.mode = RESAMPLE_UNCROSS_MODE;
    rsp_cfg.src_ch = 1;
    rsp_cfg.dest_ch = 1;
    rsp_cfg.max_indata_bytes = 1024;
    rsp_cfg.task_prio = 6;
    filter = rsp_filter_init(&rsp_cfg);
    if (filter == NULL) {
        audio_pipeline_deinit(stream->pipeline);
        stream->pipeline = NULL;
        return ESP_ERR_NO_MEM;
    }
    if (audio_pipeline_register(stream->pipeline, filter, "filter") != ESP_OK) {
        audio_element_deinit(filter);
        audio_pipeline_deinit(stream->pipeline);
        stream->pipeline = NULL;
        return ESP_FAIL;
    }
    link_tag[2] = "filter";
    linked_num = 3;
    audio_element_set_write_cb(filter, write_cb, NULL);
#else
    audio_element_set_write_cb(stream->mp3_decode, write_cb, NULL);
#endif

    // 6. 链接和运行 Pipeline，如果失败则清理
    if (audio_pipeline_link(stream->pipeline, &link_tag[0], linked_num) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to link pipeline");
        audio_pipeline_deinit(stream->pipeline);
        stream->pipeline = NULL;
        return ESP_FAIL;
    }

    // 6. 运行 Pipeline，如果失败则清理
    if (audio_pipeline_run(stream->pipeline) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to run pipeline");
        audio_pipeline_deinit(stream->pipeline);
        stream->pipeline = NULL;
        return ESP_FAIL;
    }

    // 7. 特殊处理 RAW stream
    if (strcmp(reader_tag, "raw") == 0) {
        stream->raw_stream_writer = stream_reader;
    }

    // 8. 成功后，更新全局指针
    xSemaphoreTake(g_mutex, portMAX_DELAY);
    g_stream = stream;
    xSemaphoreGive(g_mutex);

    return ESP_OK;
}

/**
 * @brief 从文件系统创建MP3流
 * @param path 文件路径
 * @param stream MP3流结构体指针
 * @param write_cb 写入回调函数
 * @return ESP_OK 成功，其他值表示错误
 */
static esp_err_t audio_fs_mp3_create(const char* path, mp3_stream_t* stream, stream_func write_cb) {
    if (!stream || !path) {
        return ESP_ERR_INVALID_ARG;
    }

    ESP_LOGI(TAG, "fatfs path start: %s", path);

    fatfs_stream_cfg_t fatfs_reader = FATFS_STREAM_CFG_DEFAULT();
    fatfs_reader.type = AUDIO_STREAM_READER;
    audio_element_handle_t fatfs_stream_reader = fatfs_stream_init(&fatfs_reader);
    if (fatfs_stream_reader == NULL) {
        return ESP_FAIL;
    }
    audio_element_set_uri(fatfs_stream_reader, path);

    esp_err_t ret = create_mp3_stream_common(fatfs_stream_reader, stream, write_cb, "fatfs");
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create mp3 stream common, deinit fatfs stream");
        audio_element_deinit(fatfs_stream_reader);
    }
    return ret;
}

/**
 * @brief 从HTTP创建MP3流
 * @param url HTTP URL
 * @param stream MP3流结构体指针
 * @param write_cb 写入回调函数
 * @return ESP_OK 成功，其他值表示错误
 */
static esp_err_t audio_http_mp3_create(const char* url, mp3_stream_t* stream, stream_func write_cb) {
    if (!stream || !url) {
        return ESP_ERR_INVALID_ARG;
    }

    ESP_LOGI(TAG, "http url start: %s", url);

    http_stream_cfg_t http_cfg = HTTP_STREAM_CFG_DEFAULT();
    http_cfg.out_rb_size = 8 * 1024;
    http_cfg.type = AUDIO_STREAM_READER;
    http_cfg.task_prio = 6;
    http_cfg.task_core = 0;
    audio_element_handle_t http_stream_reader = http_stream_init(&http_cfg);
    if (http_stream_reader == NULL) {
        return ESP_FAIL;
    }
    audio_element_set_uri(http_stream_reader, url);
    audio_element_run(http_stream_reader);

    esp_err_t ret = create_mp3_stream_common(http_stream_reader, stream, write_cb, "http");
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create mp3 stream common, deinit http stream");
        audio_element_deinit(http_stream_reader);
    }
    return ret;
}

/**
 * @brief 从原始数据创建MP3流
 * @param stream MP3流结构体指针
 * @param write_cb 写入回调函数
 * @return ESP_OK 成功，其他值表示错误
 */
static esp_err_t audio_raw_mp3_create(mp3_stream_t* stream, stream_func write_cb) {
    if (!stream) {
        return ESP_ERR_INVALID_ARG;
    }

    ESP_LOGI(TAG, "raw start");

    raw_stream_cfg_t raw_cfg = RAW_STREAM_CFG_DEFAULT();
    raw_cfg.out_rb_size = 8 * 1024;
    raw_cfg.type = AUDIO_STREAM_READER;
    audio_element_handle_t raw_stream_reader = raw_stream_init(&raw_cfg);
    if (raw_stream_reader == NULL) {
        return ESP_FAIL;
    }

    esp_err_t ret = create_mp3_stream_common(raw_stream_reader, stream, write_cb, "raw");
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create mp3 stream common, deinit raw stream");
        audio_element_deinit(raw_stream_reader);
    }
    return ret;
}

/**
 * @brief 反初始化MP3流
 * @param stream MP3流结构体指针
 */
static void audio_mp3_steam_deinit(mp3_stream_t* stream) {
    if (!stream || !stream->pipeline) {
        return;
    }

    audio_player_raw_mp3_write_finish();
    audio_pipeline_stop(stream->pipeline);
    audio_pipeline_wait_for_stop(stream->pipeline);

    xSemaphoreTake(g_mutex, portMAX_DELAY);
    if (g_stream == stream) {
        g_stream = NULL;
    }
    xSemaphoreGive(g_mutex);

    audio_pipeline_deinit(stream->pipeline);
    memset(stream, 0, sizeof(mp3_stream_t));
}

/**
 * @brief MP3写入回调函数
 * @param el 音频元素句柄
 * @param buf 数据缓冲区
 * @param len 数据长度
 * @param wait_time 等待时间
 * @param ctx 上下文指针
 * @return 写入的字节数
 */
static int mp3_wr_cb(audio_element_handle_t el, char* buf, int len, TickType_t wait_time, void* ctx) {
    audio_element_info_t info = {0};
    bool sync_pcm = audio_element_getinfo(el, &info) == ESP_OK &&
        info.sample_rates == 16000 && info.channels == 1 && info.bits == 16;
    return audio_hardware_data_write(buf, len, sync_pcm);
}

/**
 * @brief MP3 URL任务函数
 * @param arg 任务参数
 */
static void mp3_url_task(void* arg) {
    ESP_LOGI(TAG, "mp3 url task start");
    audio_ctrl_t output_ctrl = AUDIO_CTRL_MUTE;

    mp3_stream_t mp3_stream = {.pipeline = NULL};
    if (g_audio_output_ctrl) {
        g_audio_output_ctrl(AUDIO_CTRL_MUTE);  // 初始状态设为静音
    }

    char* url = NULL;
    uint32_t mute_ticks = 0;

    for (;;) {
        EventBits_t event = xEventGroupWaitBits(g_audio_player_group, AUDIO_PLAYER_EVENT_UPDATE, pdTRUE, pdFALSE, pdMS_TO_TICKS(20));

        // 新增下面这行：在延时后，直接获取事件组的当前所有位
        EventBits_t current_bits = xEventGroupGetBits(g_audio_player_group);
        // 将判断条件从 event 改为 current_bits
        if (current_bits & AUDIO_PLAYER_EVENT_NEED_STOP) {
            ESP_LOGI(TAG, "mp3 stream recv stop signal, deinit now !!!");
            xEventGroupSetBits(g_audio_player_group, AUDIO_PLAYER_EVENT_USER_EXIT);
            audio_mp3_steam_deinit(&mp3_stream);
            mp3_stream.pipeline = NULL;
            audio_hardware_write_reset();
            // 清除播放队列
            char* url_1 = NULL;
            while (xQueueReceive(g_mp3_url_queue, &url_1, 0) == pdTRUE) {
                free(url_1);
            }
        }

        // 已经完全完成了音频发送
        if (mp3_stream.pipeline == NULL && audio_player_get_remaining_size() == 0) {
            // 延迟200ms后设置静音
            if (output_ctrl == AUDIO_CTRL_UNMUTE) {
                if (mute_ticks == 0) {
                    mute_ticks = pdMS_TO_TICKS(200) + xTaskGetTickCount();
                } else if (mute_ticks < xTaskGetTickCount()) {
                    ESP_LOGI(TAG, "mp3 player stream finish, mute !!!");
                    if (g_audio_output_ctrl) {
                        g_audio_output_ctrl(AUDIO_CTRL_MUTE);  // 设置静音
                    }
                    audio_hardware_data_write_status(0, 1);
                    output_ctrl = AUDIO_CTRL_MUTE;
                    mute_ticks = 0;
                }
            }
        } else {
            mute_ticks = 0;
        }

        if (mp3_stream.pipeline) {
            audio_element_state_t state = audio_element_get_state(mp3_stream.mp3_decode);
            if (state == AEL_STATE_FINISHED || state == AEL_STATE_ERROR) {
                audio_mp3_steam_deinit(&mp3_stream);
                mp3_stream.pipeline = NULL;
                ESP_LOGI(TAG, "mp3 decode stream finish, deinit !!!");
            }
        }

        if (mp3_stream.pipeline == NULL) {
            if (xQueueReceive(g_mp3_url_queue, &url, 0) == pdTRUE) {
                if (output_ctrl == AUDIO_CTRL_MUTE) {
                    ESP_LOGI(TAG, "mp3 player stream running, unmute !!!");
                    if (g_audio_output_ctrl) {
                        g_audio_output_ctrl(AUDIO_CTRL_UNMUTE);
                    }
                    audio_hardware_data_write_status(1, 0);
                    output_ctrl = AUDIO_CTRL_UNMUTE;
                }
                
                xEventGroupClearBits(g_audio_player_group, AUDIO_PLAYER_EVENT_USER_EXIT);
                if (strstr(url, MP3_URL_FROM_FILE) == url) {
                    audio_fs_mp3_create(url + strlen(MP3_URL_FROM_FILE), &mp3_stream, mp3_wr_cb);
                } else if (strncmp(url, MP3_URL_FROM_RAW, strlen(MP3_URL_FROM_RAW)) == 0) {
                    audio_raw_mp3_create(&mp3_stream, mp3_wr_cb);
                } else if (strncmp(url, MP3_FINISH_URL_MASK, strlen(MP3_FINISH_URL_MASK)) == 0) {
                } else {
                    audio_http_mp3_create(url, &mp3_stream, mp3_wr_cb);
                }
                free(url);
            }
        }

        if (mp3_stream.pipeline) {
            xEventGroupSetBits(g_audio_player_group, AUDIO_PLAYER_EVENT_RUNNING | AUDIO_PLAYER_EVENT_PIPELINE_RUNNING);
            xEventGroupClearBits(g_audio_player_group, AUDIO_PLAYER_EVENT_IDLE | AUDIO_PLAYER_EVENT_PIPELINE_IDLE);
        } else {
            xEventGroupClearBits(g_audio_player_group, AUDIO_PLAYER_EVENT_PIPELINE_RUNNING);
            if (audio_player_get_remaining_size() == 0) {
                xEventGroupSetBits(g_audio_player_group, AUDIO_PLAYER_EVENT_IDLE | AUDIO_PLAYER_EVENT_PIPELINE_IDLE);
                xEventGroupClearBits(g_audio_player_group, AUDIO_PLAYER_EVENT_RUNNING);
            } else {
                xEventGroupSetBits(g_audio_player_group, AUDIO_PLAYER_EVENT_RUNNING | AUDIO_PLAYER_EVENT_PIPELINE_IDLE);
                xEventGroupClearBits(g_audio_player_group, AUDIO_PLAYER_EVENT_IDLE);
            }
        }
        xEventGroupClearBits(g_audio_player_group, AUDIO_PLAYER_EVENT_NEED_STOP);
    }

    vTaskDelete(NULL);
}

/**
 * @brief 初始化音频播放器
 * @param output_ctrl 音频输出控制回调函数
 * @param data_write 音频数据写入回调函数
 */
void audio_player_init() {
    if (g_mutex == NULL) {
        g_mutex = xSemaphoreCreateMutex();
    }
    if (g_mp3_url_queue == NULL) {
        g_mp3_url_queue = xQueueCreate(5, sizeof(char*));
    }
    if (g_audio_player_group == NULL) {
        g_audio_player_group = xEventGroupCreate();
    }
    g_stream = NULL;

    qmsd_thread_create(mp3_url_task, "audio mp3", 3 * 1024 + 256, NULL, 11, NULL, 1, 1);
}

void audio_player_set_output_ctrl(audio_output_ctrl_t output_ctrl) {
    g_audio_output_ctrl = output_ctrl;
}

uint32_t audio_player_generation(void) {
    return g_play_generation;
}

uint32_t audio_player_force_stop_count(void) {
    return g_force_stop_count;
}

bool audio_player_output_active(void) {
    if (xEventGroupGetBits(g_audio_player_group) & AUDIO_PLAYER_EVENT_RUNNING) return true;
    return audio_player_get_remaining_size() != 0;
}

/**
 * 有限等待的停止：2000 ms 级的停音期限从“上层声明 MANUAL 的单调时刻”起算，
 * 这里只保证不会无限等待；超时必须由调用方进入故障态，而不是当作已停止。
 */
esp_err_t audio_player_stop_and_wait_timeout(uint32_t timeout_ms) {
    if ((xEventGroupGetBits(g_audio_player_group) & (AUDIO_PLAYER_EVENT_IDLE | AUDIO_PLAYER_EVENT_NONE)) &&
        (g_mp3_url_queue == NULL || uxQueueMessagesWaiting(g_mp3_url_queue) == 0)) {
        return ESP_OK;
    }
    g_force_stop_count++;
    TickType_t begin = xTaskGetTickCount();
    xEventGroupSetBits(g_audio_player_group, AUDIO_PLAYER_EVENT_NEED_STOP | AUDIO_PLAYER_EVENT_UPDATE);
    while (xEventGroupGetBits(g_audio_player_group) & AUDIO_PLAYER_EVENT_NEED_STOP) {
        if (pdTICKS_TO_MS(xTaskGetTickCount() - begin) >= timeout_ms) {
            ESP_LOGE(TAG, "stop timeout: NEED_STOP not cleared in %" PRIu32 " ms", timeout_ms);
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    uint32_t waited = pdTICKS_TO_MS(xTaskGetTickCount() - begin);
    uint32_t remaining = waited >= timeout_ms ? 0 : (timeout_ms - waited);
    EventBits_t bits = xEventGroupWaitBits(g_audio_player_group, AUDIO_PLAYER_EVENT_IDLE,
                                           pdFALSE, pdFALSE, pdMS_TO_TICKS(remaining));
    if ((bits & AUDIO_PLAYER_EVENT_IDLE) == 0) {
        ESP_LOGE(TAG, "stop timeout: player still not idle after %" PRIu32 " ms", timeout_ms);
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

void audio_player_stop_and_wait(void) {
    (void)audio_player_stop_and_wait_timeout(CONFIG_AUDIO_STOP_TIMEOUT_MS);
}

// 只是MP3 stream pipeline 完成, 并没有完成播放
void audio_player_wait_stream_pipeline_finish(void) {
    xEventGroupWaitBits(g_audio_player_group, AUDIO_PLAYER_EVENT_PIPELINE_IDLE, pdFALSE, pdFALSE, portMAX_DELAY);
}

void audio_player_wait_stream_pipeline_running(void) {
    xEventGroupWaitBits(g_audio_player_group, AUDIO_PLAYER_EVENT_PIPELINE_RUNNING, pdFALSE, pdFALSE, portMAX_DELAY);
}

/**
 * @brief 写入原始MP3数据
 * @param buf 数据缓冲区
 * @param len 数据长度
 * @return ESP_OK 成功，其他值表示错误
 */
esp_err_t audio_player_raw_mp3_write(char* buf, int len) {
    if (!g_stream) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!g_stream->pipeline) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!buf || len <= 0) {
        return ESP_ERR_INVALID_ARG;
    }
    audio_element_err_t ret = ESP_OK;
    xSemaphoreTake(g_mutex, portMAX_DELAY);
    if (g_stream->raw_stream_writer) {
        ret = audio_element_output(g_stream->raw_stream_writer, buf, len);
    } else {
        ret = ESP_ERR_INVALID_STATE;
    }
    xSemaphoreGive(g_mutex);

    return ret;
}

void audio_player_raw_mp3_finish_and_restart(void) {
    audio_player_raw_mp3_write_finish();
    vTaskDelay(pdMS_TO_TICKS(20));
    audio_player_wait_stream_pipeline_finish();
    if ((xEventGroupGetBits(g_audio_player_group) & AUDIO_PLAYER_EVENT_USER_EXIT) == 0) {
        audio_player_play_url(MP3_URL_FROM_RAW, 0);
        audio_player_wait_stream_pipeline_running();
    }
}

/**
 * @brief 完成原始MP3数据写入
 * @return ESP_OK 成功，其他值表示错误
 */
esp_err_t audio_player_raw_mp3_write_finish(void) {
    esp_err_t ret = ESP_OK;
    xSemaphoreTake(g_mutex, portMAX_DELAY);
    mp3_stream_t* stream = g_stream;
    if (stream && stream->raw_stream_writer) {
        audio_element_set_ringbuf_done(stream->raw_stream_writer);
        audio_element_abort_input_ringbuf(stream->mp3_decode);       // 强制让 mp3_decode 从 read 中跳出来
        audio_element_finish_state(stream->raw_stream_writer);
    } else {
        ret = ESP_ERR_INVALID_STATE;
    }
    xSemaphoreGive(g_mutex);
    return ret;
}

/**
 * @brief 播放指定URL的音频
 * @param url 音频URL
 */
static void play_tagged(const char* url, uint8_t restart, const char *tag);

void audio_player_play_url(const char* url, uint8_t restart) {
    play_tagged(url, restart, NULL);
}

void audio_player_play_reply(const char *url, const char *tag) {
    play_tagged(url, 1, tag);
}

static void play_tagged(const char* url, uint8_t restart, const char *tag) {
    if (url == NULL || g_mp3_url_queue == NULL) {
        return;
    }

    if (restart) {
        /* 代次先递增：旧音频的回调、完成 ACK 从这一刻起一律作废。 */
        g_play_generation++;
        audio_player_stop_and_wait();
    }

    // 分配内存并复制URL
    char* url_copy = strdup(url);
    if (url_copy == NULL) {
        printf("Memory allocation failed\n");
        return;
    }

    // 处理https
    if (strncmp(url_copy, "https://", 8) == 0) {
        uint8_t str_len = strlen(url_copy);
        memmove(url_copy + 4, url_copy + 5, str_len - 5);
        url_copy[str_len - 1] = '\0';
    }

    // 发送到队列
    if (restart) reply_tag_arm(tag);
    if (xQueueSend(g_mp3_url_queue, &url_copy, 0) != pdTRUE) {
        ESP_LOGE(TAG, "URL queue is full, dropping URL: %s", url_copy);
        if (restart) reply_tag_cancel();
        free(url_copy);
    }

    xEventGroupSetBits(g_audio_player_group, AUDIO_PLAYER_EVENT_UPDATE);
}

/**
 * @brief 检查音频播放器是否正在运行
 * @return 1 正在运行，0 未运行
 */
int audio_player_in_running(void) {
    return xEventGroupGetBits(g_audio_player_group) & AUDIO_PLAYER_EVENT_RUNNING ? 1 : 0;
}

esp_audio_handle_t audio_user_get_player(void) {
    return NULL;
}

void audio_player_stop_speak() {
    audio_player_stop_and_wait();
}
