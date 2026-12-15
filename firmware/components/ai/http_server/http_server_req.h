#ifndef __HTTP_SERVER_REQ_H__
#define __HTTP_SERVER_REQ_H__

#include "esp_err.h"
#include "qmsd_ota.h"

esp_err_t http_req_ota(const char* version, char* productId);

char* ota_get_info_url();

#endif
