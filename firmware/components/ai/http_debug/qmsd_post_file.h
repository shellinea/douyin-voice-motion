#pragma once
#include "esp_log.h"

esp_err_t post_pcm(uint16_t sample_rates, uint16_t bits, uint8_t channel, uint8_t* buffer, uint32_t buffer_len);

esp_err_t post_file(const char* file_name, uint8_t* buffer, uint32_t buffer_len);
