#include "esp_http_client.h"
#include "esp_err.h"
#include "esp_log.h"

#define TAG "FILE POST"

static esp_err_t http_post_handler(esp_http_client_event_t *evt) {
    if (evt->event_id == HTTP_EVENT_ON_HEADER) {
       
    } else if (evt->event_id == HTTP_EVENT_ON_CONNECTED) {

    } else if (evt->event_id == HTTP_EVENT_ON_DATA) {
        
    }
    return ESP_OK;
}

esp_err_t post_pcm(uint16_t sample_rates, uint16_t bits, uint8_t channel, uint8_t* buffer, uint32_t buffer_len) {
    if (buffer_len == 0) {
        return ESP_OK;
    }

    esp_http_client_config_t config = {
        .url = "http://192.0.2.1:9898/wav_upload",
        .event_handler = http_post_handler,
        .method = HTTP_METHOD_POST,
        .user_agent = "CATEYES",
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    esp_http_client_set_method(client, HTTP_METHOD_POST);
    char dat[10] = {0};
    snprintf(dat, sizeof(dat), "%d", sample_rates);
    esp_http_client_set_header(client, "x-audio-sample-rates", dat);
    memset(dat, 0, sizeof(dat));
    snprintf(dat, sizeof(dat), "%d", bits);
    esp_http_client_set_header(client, "x-audio-bits", dat);
    memset(dat, 0, sizeof(dat));
    snprintf(dat, sizeof(dat), "%d", channel);
    esp_http_client_set_header(client, "x-audio-channel", dat);
    memset(dat, 0, sizeof(dat));
    snprintf(dat, sizeof(dat), "%"PRId32"", buffer_len);
    esp_http_client_set_header(client, "x-audio-length", dat);
    esp_http_client_set_header(client, "content-type", "multipart/form-data");
   
    esp_http_client_set_post_field(client, (char *)buffer, buffer_len);
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK && esp_http_client_get_status_code(client) == 200) {
        ESP_LOGI(TAG, "HTTP post success");
    } else {
        ESP_LOGE(TAG, "HTTP post request failed: %s", esp_err_to_name(err));
        err = ESP_FAIL;
    }
    esp_http_client_cleanup(client);
    return err;
}

esp_err_t post_file(const char* file_name, uint8_t* buffer, uint32_t buffer_len) {
    if (buffer_len == 0) {
        return ESP_OK;
    }

    esp_http_client_config_t config = {
        .url = "http://192.0.2.1:9898/file_upload",
        .event_handler = http_post_handler, 
        .method = HTTP_METHOD_POST,
        .user_agent = "CATEYES",
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    esp_http_client_set_method(client, HTTP_METHOD_POST);
    char dat[10] = {0};
    esp_http_client_set_header(client, "file-name", file_name);
    memset(dat, 0, sizeof(dat));
    snprintf(dat, sizeof(dat), "%"PRId32"", buffer_len);
    esp_http_client_set_header(client, "file-length", dat);
    esp_http_client_set_header(client, "content-type", "multipart/form-data");
   
    esp_http_client_set_post_field(client, (char *)buffer, buffer_len);
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK && esp_http_client_get_status_code(client) == 200) {
        ESP_LOGI(TAG, "HTTP post success");
    } else {
        ESP_LOGE(TAG, "HTTP post request failed: %s", esp_err_to_name(err));
        err = ESP_FAIL;
    }
    esp_http_client_cleanup(client);
    return err;
}
