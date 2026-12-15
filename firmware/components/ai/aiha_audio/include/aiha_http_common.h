
#pragma once

#include "esp_http_client.h"

#define AI_TASK_IN_PSRAM 1

void aiha_http_set_production_id(const char* production_id);

const char* aiha_get_production_id();

char* aiha_get_device_id();

void aiha_request_add_sign(esp_http_client_handle_t client);

void http_sync_time_from_event(esp_http_client_event_t* evt);
