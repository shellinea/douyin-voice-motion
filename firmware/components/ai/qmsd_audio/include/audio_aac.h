#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/ringbuf.h"
#include "stdint.h"
#include "ringbuf.h"

#define AAC_DATA_MAX_LEN 5 * 1024

typedef struct {
    uint8_t* data;
    uint32_t data_len;
    uint32_t pos;
    uint32_t vad_first_entry;
    uint8_t exit;
    RingbufHandle_t rb;
} aac_data_t;

aac_data_t* audio_aac_read_start();

void audio_aac_read_end(aac_data_t* aac_data);

void audio_aac_read_deinit(aac_data_t* aac_data);

void audio_aac_raw_data_in(uint8_t* data, uint32_t len);
