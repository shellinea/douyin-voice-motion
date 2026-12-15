#pragma once

#include <stdbool.h>
#include "stdint.h"
#include "esp_err.h"

#include "aiha_http_allinone.h"

// tts
typedef void (*aiha_tts_cb_t)(const char* url, void* user_data);

void aiha_request_tts(const char* text, void* user_data);

void aiha_request_tts_set_cb(aiha_tts_cb_t cb);
