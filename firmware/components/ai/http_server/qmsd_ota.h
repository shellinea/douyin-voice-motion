#pragma once

#include "esp_err.h"

esp_err_t ota_start(const char* url);

void ota_get_status(uint8_t* percent, uint8_t* status);
