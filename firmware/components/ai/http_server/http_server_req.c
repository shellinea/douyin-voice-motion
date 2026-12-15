#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "qmsd_ota.h"
#include "qmsd_utils.h"
#include "qmsd_ota.h"

#define OTA_URL_FORMAT "http://admin.8ms.xyz/iot/ota/checkUpdate"

#define TAG "http_server_req"

// static ota_info_t* g_ota_info;
static char g_ota_url[512];

typedef struct {
    uint8_t* data;
    uint32_t pos;
    uint32_t max_len;
} http_data_t;

static int compare_versions(const char* version1, const char* version2) {
    int major1 = 0, minor1 = 0, patch1 = 0;
    int major2 = 0, minor2 = 0, patch2 = 0;

    int ret1 = sscanf(version1, "v%d.%d.%d", &major1, &minor1, &patch1);
    int ret2 = sscanf(version2, "v%d.%d.%d", &major2, &minor2, &patch2);

    // 检查 sscanf 返回值，确保成功解析三个整数
    if (ret1 != 3 || ret2 != 3) {
        return -3;  // 返回 -3 表示解析错误
    }
    if (major1 != major2) {
        return major1 - major2;
    }
    if (minor1 != minor2) {
        return minor1 - minor2;
    }
    return patch1 - patch2;
}

static esp_err_t http_req_default_handler(esp_http_client_event_t* evt) {
    if (evt->event_id == HTTP_EVENT_ON_HEADER) {
        if (qmsd_get_time_sec() < 1720362224 && strcmp(evt->header_key, "Date") == 0) {
            struct tm tm;
            time_t timestamp;

            if (strptime(evt->header_value, "%a, %d %b %Y %H:%M:%S GMT", &tm) == NULL) {
                ESP_LOGE(TAG, "Failed to parse date string\n");
                return ESP_OK;
            }
            tm.tm_isdst = -1;  // 告诉mktime不要使用夏令时
            timestamp = mktime(&tm);

            if (timestamp == -1) {
                ESP_LOGE(TAG, "Failed to convert to timestamp\n");
                return ESP_OK;
            }
            timestamp += 8 * 60 * 60;
            qmsd_time_set_time(timestamp);
            ESP_LOGI(TAG, "Timestamp from: %ld\n", (long)timestamp);
        }
    } else if (evt->event_id == HTTP_EVENT_ON_CONNECTED) {
    } else if (evt->event_id == HTTP_EVENT_ON_DATA) {
        http_data_t* data = (http_data_t*)evt->user_data;
        if (data->pos + evt->data_len > data->max_len) {
            return ESP_FAIL;
        }
        // ESP_LOG_BUFFER_HEX(TAG, evt->data, evt->data_len);
        // ESP_LOGI(TAG, "Copying %d bytes into position %d", evt->data_len, data->pos);
        memcpy(data->data + data->pos, evt->data, evt->data_len);
        data->pos += evt->data_len;
        data->data[data->pos] = 0;
        // ESP_LOGI(TAG, "Data copied. New position: %d", data->pos);
    }
    return ESP_OK;
}

esp_err_t http_req_ota(const char* version, char* productId) {
    http_data_t data;
    data.max_len = 10 * 1024;
    data.pos = 0;
    data.data = heap_caps_malloc(10 * 1024, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    if (data.data == NULL) {
        ESP_LOGE(TAG, "Memory allocation for data failed");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "request: %s", OTA_URL_FORMAT);

    esp_http_client_config_t config = {
        .url = OTA_URL_FORMAT,
        .event_handler = http_req_default_handler,
        .method = HTTP_METHOD_POST,
        .user_agent = "CATEYES",
        .user_data = &data,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        ESP_LOGE(TAG, "Init http client failed");
        free(data.data);
        return ESP_FAIL;
    }
    esp_http_client_set_method(client, HTTP_METHOD_POST);

    uint8_t mac[8];
    esp_efuse_mac_get_default(mac);
    char mac_str[20];
    sprintf(mac_str, "%02x%02x%02x%02x%02x%02x", MAC2STR(mac));

    char properties[200];
    snprintf(properties, sizeof(properties), "{\n\t\"productId\": \"%s\",\n\t\"deviceId\": \"%s\",\n\t\"version\": \"%s\"\n}", productId, mac_str, version);
    uint32_t len = strlen(properties);
    ESP_LOGI(TAG, "%s", properties);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, properties, len);
    esp_err_t err = esp_http_client_perform(client);
    if (err != ESP_OK || esp_http_client_get_status_code(client) != 200) {
        ESP_LOGE(TAG, "HTTP ota failed: %s, code: %d", esp_err_to_name(err), esp_http_client_get_status_code(client));
        if (data.pos) {
            ESP_LOGE(TAG, "HTTP ota get talk response: %s", data.data);
        }
        esp_http_client_cleanup(client);
        free(data.data);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "服务器返回的 JSON 数据: %s", data.data);
    cJSON* json = cJSON_Parse((char*)data.data);
    if (json == NULL) {
        ESP_LOGE(TAG, "JSON 解析失败, %s", data.data);
        esp_http_client_cleanup(client);
        free(data.data);
        return ESP_FAIL;
    }

    cJSON* datas = cJSON_GetObjectItem(json, "data");
    if (datas == NULL) {
        ESP_LOGE(TAG, "datas is NULL");
        cJSON_Delete(json);
        esp_http_client_cleanup(client);
        free(data.data);
        return ESP_FAIL;
    }

    cJSON* versionItem = cJSON_GetObjectItem(datas, "version");
    cJSON* urlItem = cJSON_GetObjectItem(datas, "url");
    cJSON* firmwareSizeItem = cJSON_GetObjectItem(datas, "firmwareSize");
    if (versionItem == NULL || urlItem == NULL || firmwareSizeItem == NULL || !cJSON_IsString(versionItem) || !cJSON_IsString(urlItem)) {
        ESP_LOGE(TAG, "Invalid JSON structure");
        cJSON_Delete(json);
        esp_http_client_cleanup(client);
        free(data.data);
        return ESP_FAIL;
    }

    if (strlen(versionItem->valuestring) == 0) {
        ESP_LOGE(TAG, "Version field is empty");
        cJSON_Delete(json);
        esp_http_client_cleanup(client);
        free(data.data);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "~~~~~~ %s %s %d\n", versionItem->valuestring, urlItem->valuestring, firmwareSizeItem->valueint);

    if (compare_versions(versionItem->valuestring, SOFT_VERSION) > 0) {
        strncpy(g_ota_url, urlItem->valuestring, sizeof(g_ota_url) - 1);
        g_ota_url[sizeof(g_ota_url) - 1] = '\0';
    }else {
        cJSON_Delete(json);
        esp_http_client_cleanup(client);
        free(data.data);
        return ESP_FAIL;
    }

    cJSON_Delete(json);
    esp_http_client_cleanup(client);
    free(data.data);
    return ESP_OK;
}

char* ota_get_info_url() {
    return g_ota_url;
}
