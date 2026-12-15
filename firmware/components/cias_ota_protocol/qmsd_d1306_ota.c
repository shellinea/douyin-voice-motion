#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "driver/uart.h"
#include "cias_ota.h"
#include "qmsd_d1306_ota.h"

static const char *TAG = "QMSD_OTA";

// 添加内存检查工具函数
static bool check_heap_available(size_t required_size)
{
    uint32_t free_heap = esp_get_free_heap_size();
    if (free_heap < required_size) {
        ESP_LOGW(TAG, "Insufficient memory: %lu bytes free, %lu required", 
                free_heap, (uint32_t)required_size);
        return false;
    }
    return true;
}

/**
 * @brief 初始化OTA功能
 * 
 * @return true 初始化成功
 * @return false 初始化失败
 */
bool qmsd_d1306_ota_init(void)
{
    ESP_LOGI(TAG, "Initializing QMSD OTA module");
    
    // 检查可用内存
    if (!check_heap_available(20000)) {
        ESP_LOGE(TAG, "Not enough memory to initialize OTA");
        return false;
    }
    
    // 记录内存使用情况
    ESP_LOGI(TAG, "Free heap before OTA initialization: %lu bytes", esp_get_free_heap_size());
    
    // 调用底层OTA初始化函数
    bool result = cias_ota_init();
    
    // 记录初始化后的内存状态
    ESP_LOGI(TAG, "Free heap after OTA initialization: %lu bytes", esp_get_free_heap_size());
    
    return result;
}

/**
 * @brief 使用串口OTA协议从URL下载并更新从设备固件
 * 
 * @param firmware_url 固件下载URL (HTTP/HTTPS)
 * @return true 更新成功
 * @return false 更新失败
 */
bool qmsd_d1306_ota_update_firmware_from_url(const char *firmware_url)
{
    ESP_LOGI(TAG, "Starting firmware update from URL");
    
    // 检查参数
    if (firmware_url == NULL) {
        ESP_LOGE(TAG, "Firmware URL is NULL");
        return false;
    }
    
    // 检查URL长度
    if (strlen(firmware_url) > 512) {
        ESP_LOGE(TAG, "Firmware URL too long (max 512 characters)");
        return false;
    }
    if (strlen(firmware_url) < 10) {
        ESP_LOGE(TAG, "Firmware URL too short (min 10 characters)");
        return false;
    }
    // 检查可用内存
    if (!check_heap_available(40000)) {
        ESP_LOGE(TAG, "Insufficient memory for OTA update");
        return false;
    }
    
    // 记录初始内存状态
    uint32_t initial_heap = esp_get_free_heap_size();
    ESP_LOGI(TAG, "Free heap before OTA update: %lu bytes", initial_heap);
    
    // 直接调用流式OTA URL升级函数
    bool result = cias_ota_start_update_from_url(firmware_url);
    
    // 记录OTA完成后的内存状态
    ESP_LOGI(TAG, "Free heap after OTA update: %lu bytes (used: %lu bytes)", 
            esp_get_free_heap_size(), 
            initial_heap - esp_get_free_heap_size());
    
    return result;
}

/**
 * @brief 反初始化OTA功能
 * 
 * @return true 成功
 * @return false 失败
 */
bool qmsd_d1306_ota_deinit(void)
{
    ESP_LOGI(TAG, "Deinitializing QMSD OTA module");
    
    // 记录反初始化前的内存状态
    uint32_t before_deinit = esp_get_free_heap_size();
    ESP_LOGI(TAG, "Free heap before OTA deinitialization: %lu bytes", before_deinit);
    
    // 调用底层OTA反初始化函数
    bool result = cias_ota_deinit();
    
    // 记录反初始化后的内存状态
    ESP_LOGI(TAG, "Free heap after OTA deinitialization: %lu bytes (recovered: %lu bytes)", 
            esp_get_free_heap_size(),
            esp_get_free_heap_size() - before_deinit);
    
    return result;
} 