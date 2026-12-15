#ifndef __CIAS_OTA_H__
#define __CIAS_OTA_H__

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cias_ota_config.h"
#include "driver/uart.h"
#include "esp_http_client.h"

/**
 * @brief 初始化OTA模块
 * 
 * @return true 初始化成功
 * @return false 初始化失败
 */
bool cias_ota_init(void);

/**
 * @brief 开始从URL下载并OTA升级过程，使用流式处理方式
 * 
 * @param firmware_url 固件下载URL (HTTP/HTTPS)
 * @return true 升级成功
 * @return false 升级失败
 */
bool cias_ota_start_update_from_url(const char *firmware_url);

/**
 * @brief 检查从机版本
 * 
 * @return true 成功
 * @return false 失败
 */
bool cias_ota_check_version(void);

/**
 * @brief 结束OTA模块
 * 
 * @return true 成功
 * @return false 失败
 */
bool cias_ota_deinit(void);

esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *name, const char *value);

#endif /* __CIAS_OTA_H__ */ 