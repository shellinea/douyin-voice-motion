#ifndef __QMSD_D1306_OTA_H__
#define __QMSD_D1306_OTA_H__

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include "driver/uart.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 初始化OTA功能
 * 
 * @return true 初始化成功
 * @return false 初始化失败
 */
bool qmsd_d1306_ota_init();

/**
 * @brief 使用串口OTA协议从URL下载并更新从设备固件
 * 
 * @param firmware_url 固件下载URL (HTTP/HTTPS)
 * @return true 更新成功
 * @return false 更新失败
 */
bool qmsd_d1306_ota_update_firmware_from_url(const char *firmware_url);

/**
 * @brief 反初始化OTA功能
 * 
 * @return true 成功
 * @return false 失败
 */
bool qmsd_d1306_ota_deinit(void);

#ifdef __cplusplus
}
#endif

#endif /* __QMSD_D1306_OTA_H__ */ 