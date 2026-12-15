#ifndef __CIAS_UART_H__
#define __CIAS_UART_H__

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "esp_system.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

// UART缓冲区大小 - 设置为OTA包大小的2倍，确保有足够空间
#define UART_RCV_BUF_SIZE                (128)  // 4096 * 2

/**
 * @brief 初始化OTA串口
 * 
 * @return bool 成功返回true，失败返回false
 */
bool cias_uart_init(void);

/**
 * @brief 通过串口发送数据
 * 
 * @param data 数据缓冲区
 * @param len 数据长度
 * @return int 实际发送的数据长度
 */
int cias_uart_send(const uint8_t *data, size_t len);

/**
 * @brief 从串口接收数据
 * 
 * @param data 数据缓冲区
 * @param max_len 缓冲区最大长度
 * @param timeout_ms 超时时间(毫秒)
 * @return int 实际接收的数据长度，超时或错误返回-1
 */
int cias_uart_recv(uint8_t *data, size_t max_len, uint32_t timeout_ms);

/**
 * @brief 反初始化OTA串口
 */
void cias_uart_deinit(void);

/**
 * @brief 设置OTA标志
 * 
 * @param flag OTA标志，true表示系统OTA，false表示非系统OTA
 */
void cias_uart_set_ota_flag(bool flag);

/**
 * @brief 获取OTA标志
 * 
 * @return bool OTA标志，true表示系统OTA，false表示非系统OTA
 */
bool cias_uart_get_ota_flag(void);

/**
 * @brief 清空串口接收缓冲区数据
 */
void cias_uart_clear_buffer(void);

/**
 * @brief 释放UART信号量，用于唤醒等待数据的线程
 */
void cias_uart_give_semaphore(void);

/**
 * @brief 将数据复制到UART接收缓冲区
 * 
 * @param data 源数据缓冲区
 * @param len 数据长度
 */
void cias_uart_memcpy_buffer(uint8_t *data, size_t len);

#endif /* __CIAS_UART_H__ */ 