#include "esp_http_client.h"
#include "esp_mac.h"
#include "mbedtls/md5.h"
#include "aiha_http_common.h"
#include "qmsd_utils.h"

#define TAG "aiha.com"

static char g_production_id[52];

void aiha_http_set_production_id(const char* production_id) {
    strncpy(g_production_id, production_id, sizeof(g_production_id) - 1);
}

const char* aiha_get_production_id() {
    return g_production_id;
}

char* aiha_get_device_id() {
    static char device_id[25];

    if (device_id[0] == '\0') {
        uint8_t mac[8];
        esp_efuse_mac_get_default(mac);
        sprintf(device_id, "%02x%02x%02x%02x%02x%02x", MAC2STR(mac));
    }
    return device_id;
}


/* 添加签名 */
void aiha_request_add_sign(esp_http_client_handle_t client) {
    char timestamp[32];
    snprintf(timestamp, 32, "%" PRIu64, qmsd_get_time_ms());

    char nonce[32];
    sprintf(nonce, "%d", rand() % 100000);
    char* device_id = aiha_get_device_id();

    char sign[33];
    int len = snprintf(NULL, 0, "%s%s%s%s", g_production_id, device_id, timestamp, nonce);
    char str_to_sign[len];
    snprintf(str_to_sign, len + 1, "%s%s%s%s", g_production_id, device_id, timestamp, nonce);

    unsigned char md5sum[16];
    mbedtls_md5((const unsigned char*)str_to_sign, strlen(str_to_sign), md5sum);

    for (int i = 0; i < 16; ++i) {
        sprintf(sign + i * 2, "%02x", md5sum[i]);
    }
    esp_http_client_set_header(client, "deviceId", device_id);
    esp_http_client_set_header(client, "sign", sign);
    esp_http_client_set_header(client, "nonce", nonce);
    esp_http_client_set_header(client, "timestamp", timestamp);

    ESP_LOGI(TAG, "%s %s %s -> %s ", device_id, timestamp, nonce, sign);
}

void http_sync_time_from_event(esp_http_client_event_t* evt) {
    if (qmsd_get_time_sec() > 1720362224 || strcmp(evt->header_key, "Date") != 0) {
        return;
    }
    struct tm tm;
    time_t timestamp;

    // 解析时间字符串
    if (strptime(evt->header_value, "%a, %d %b %Y %H:%M:%S GMT", &tm) == NULL) {
        ESP_LOGE(TAG, "Failed to parse date string\n");
        return;
    }

    // 将tm结构体中的时间转换为时间戳
    tm.tm_isdst = -1; // 告诉mktime不要使用夏令时
    timestamp = mktime(&tm);

    if (timestamp == -1) {
        ESP_LOGE(TAG, "Failed to convert to timestamp\n");
        return;
    }
    timestamp += 8 * 60 * 60;
    qmsd_time_set_time(timestamp);
    ESP_LOGI(TAG, "Timestamp from: %ld\n", (long)timestamp);
}
