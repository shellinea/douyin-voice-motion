#include "audio_aac.h"
#include "esp_aac_enc.h"
#include "esp_log.h"
#include "esp_random.h"
#include "qmsd_utils.h"
#include "string.h"
#include "aiha_http_common.h"

#define TAG "audio.aac"

#define RB_FRAME_TIME (2 * 64)

typedef void* aac_enc_handle_t;

static ringbuf_handle_t g_rb_in;

void audio_aac_raw_data_in(uint8_t* data, uint32_t len) {
    if (g_rb_in) {
        rb_write(g_rb_in, (char*)data, len, 0);
    }
}

static void audio_aac_task(void* arg) {
    uint32_t total_read = 0;

    ESP_LOGI(TAG, "Start reading audio data");
    aac_data_t* aac_data = (aac_data_t*)arg;
    uint8_t* in_buffer = NULL;
    uint8_t* out_buffer = NULL;
    uint8_t buffer_out_stash[4096];
    uint32_t buffer_out_pos = 0;
    uint16_t sample_rate = 16000;

    aac_enc_handle_t encoder = NULL;
    esp_aac_enc_config_t aac_cfg = {
        .sample_rate = sample_rate,
        .channel = 1,
        .bit = 16,
        .bit_rate = 32000,
        .adts_used = 1,
    };
    if (esp_aac_enc_open(&aac_cfg, &encoder) != ESP_OK) {
        ESP_LOGE(TAG, "aac enc open failed");
        goto exit;
    }
    esp_aac_enc_info_t aac_info = {0};
    esp_aac_enc_get_info(encoder, &aac_info);
    int frame_time = aac_info.inbuf_size / (16000 / 1000) / 2;
    int one_frame_out_size = frame_time * (aac_cfg.bit_rate / 8) / 1000;
    int rb_frame_size = (RB_FRAME_TIME / frame_time) * one_frame_out_size - 100;

    ESP_LOGI(TAG, "aac enc size: %d, frame time: %d ms, one_frame_out_size: %d", aac_info.inbuf_size, frame_time, one_frame_out_size);
    in_buffer = heap_caps_aligned_alloc(16, aac_info.inbuf_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_DEFAULT);
    out_buffer = heap_caps_aligned_alloc(16, aac_info.outbuf_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_DEFAULT);
    uint32_t already_read = 0;
    while (1) {
        uint32_t need_read = aac_info.inbuf_size - already_read;
        int read_size = rb_read(g_rb_in, (char*)in_buffer + already_read, need_read, pdMS_TO_TICKS(10));
        // ESP_LOGI(TAG, "%d - %" PRIu32, read_size, already_read);
        if (read_size > 0) {
            already_read += read_size;
            total_read += read_size;
        }
        if (aac_data->exit != 0) {
            if (already_read == 0) {
                break;
            } else {
                memset(in_buffer + already_read, 0, aac_info.inbuf_size - already_read);
                already_read = aac_info.inbuf_size;
            }
        }

        if (already_read != aac_info.inbuf_size) {
            continue;
        }
        already_read = 0;
        int out_byte = 0;
        esp_err_t err = esp_aac_enc_process(encoder, in_buffer, aac_info.inbuf_size, out_buffer, &out_byte);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Why aac enc failed");
            goto exit;
        }

        memcpy(buffer_out_stash + buffer_out_pos, out_buffer, out_byte);
        buffer_out_pos += out_byte;
        if (buffer_out_pos >= rb_frame_size) {
            if (xRingbufferSend(aac_data->rb, buffer_out_stash, buffer_out_pos, pdMS_TO_TICKS(10)) != pdTRUE) {
                ESP_LOGE(TAG, "aac_raw data is full");
                break;
            }
            buffer_out_pos = 0;
        }

        if (aac_data->pos == 0 && out_byte > 0) {
            aac_data->vad_first_entry = 1;
        }
        aac_data->pos += out_byte;
    }

exit:
    if (aac_data->rb && buffer_out_pos) {
        xRingbufferSend(aac_data->rb, buffer_out_stash, buffer_out_pos, 0);
    }
    while (aac_data->exit == 0) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    ESP_LOGI(TAG, "total read: %" PRIu32, total_read);
    ringbuf_handle_t rb_stash = g_rb_in;
    g_rb_in = NULL;
    rb_reset(rb_stash);
    // 等待audio_aac_raw_data_in退出
    vTaskDelay(pdMS_TO_TICKS(2));
    rb_destroy(rb_stash);
    aac_data->exit = 2;

    extern void heap_caps_aligned_free(void* ptr);
    if (in_buffer) {
        heap_caps_aligned_free(in_buffer);
    }
    if (out_buffer) {
        heap_caps_aligned_free(out_buffer);
    }
    if (encoder) {
        esp_aac_enc_close(encoder);
    }

#if configSUPPORT_STATIC_ALLOCATION && AI_TASK_IN_PSRAM
    vTaskDeleteWithCaps(NULL);
#else
    vTaskDelete(NULL);
#endif
}

aac_data_t* audio_aac_read_start() {
    if (g_rb_in == NULL) {
        g_rb_in = rb_create(8 * 1024, 1);
    }
    rb_reset(g_rb_in);
    aac_data_t* aac_data = heap_caps_malloc(sizeof(aac_data_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_DEFAULT);
    aac_data->data_len = AAC_DATA_MAX_LEN;
    aac_data->pos = 0;
    aac_data->exit = 0;
    aac_data->data = NULL;
    aac_data->vad_first_entry = 0;
    aac_data->rb = xRingbufferCreateWithCaps(aac_data->data_len, RINGBUF_TYPE_NOSPLIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (aac_data->rb == NULL) {
        ESP_LOGE(TAG, "aac_data->rb is NULL");
        free(aac_data);
        return NULL;
    }
    qmsd_thread_create(audio_aac_task, "aichat", 8 * 1024, aac_data, 6, NULL, 1, AI_TASK_IN_PSRAM);
    return aac_data;
}

void audio_aac_read_end(aac_data_t* aac_data) {
    if (aac_data->exit == 2) {
        ESP_LOGI(TAG, "acc end");
        return;
    }
    ESP_LOGI(TAG, "start acc end");
    aac_data->exit = 1;
    while (aac_data->exit == 1) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    ESP_LOGI(TAG, "acc end");
}

void audio_aac_read_deinit(aac_data_t* aac_data) {
    if (aac_data == NULL) {
        return;
    }

    if (aac_data->rb) {
        vRingbufferDeleteWithCaps(aac_data->rb);
    }

    if (aac_data->data) {
        free(aac_data->data);
    }

    if (g_rb_in) {
        rb_destroy(g_rb_in);
        g_rb_in = NULL;
    }

    free(aac_data);
}
