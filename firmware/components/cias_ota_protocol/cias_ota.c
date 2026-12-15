#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/unistd.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_system.h"
#include "esp_log.h"
#include "cias_ota.h"
#include "cias_uart.h"
#include "cias_crc.h"
#include "esp_http_client.h"
#include "qmsd_utils.h"

static const char *TAG = "CIAS_OTA";

static uint32_t file_size;
static uint32_t pkg_count;

static cias_ota_pack_t ota_pack;
static uint8_t ota_payload_data[OTA_PACK_LENGTH + 2];
static uint8_t ota_uart_send_data[OTA_PACK_LENGTH + 8];

// 添加内存检查工具函数
static void check_memory(const char* checkpoint) {
    uint32_t free_heap = esp_get_free_heap_size();
    if (free_heap < MIN_HEAP_FOR_HTTP) {
        ESP_LOGW(TAG, "Low memory at %s: %lu bytes free", checkpoint, free_heap);
        
        // 添加主动措施
        if (free_heap < MIN_HEAP_WARNING) {
            ESP_LOGW(TAG, "Very low memory, pausing to allow resource cleanup");
            vTaskDelay(pdMS_TO_TICKS(200)); // 让出CPU时间给其他任务
            
            // 检查内存是否有所恢复
            uint32_t new_free_heap = esp_get_free_heap_size();
            ESP_LOGI(TAG, "Memory after pause: %lu bytes (change: %ld bytes)", 
                     new_free_heap, (int32_t)(new_free_heap - free_heap));
            
            // 如果内存依然极低，采取更激进的措施
            if (new_free_heap < MIN_HEAP_WARNING / 2) {
                ESP_LOGW(TAG, "Critical memory situation, extended pause");
                vTaskDelay(pdMS_TO_TICKS(1000)); // 更长的延迟
            }
        }
    }
}

// 优化日志宏，减少不必要的日志输出
#define OTA_DEBUG_LOG(fmt, ...) do { \
    if (DEBUG_LOG) { \
        ESP_LOGI(TAG, fmt, ##__VA_ARGS__); \
    } \
} while(0)

/**
 * @brief 初始化OTA数据包结构
 */
static void cias_ota_data_init(void)
{
    ota_pack.head0 = MSG_HEAD_HIGH; 
    ota_pack.head1 = MSG_HEAD_LOW; 
    ota_pack.tail = MSG_TAIL; 
    ota_pack.data = ota_payload_data; // OTA包的头尾字符是固定的，有效数据长度为OTA_PACK_LENGTH + 2
}

/**
 * @brief 构造OTA查询版本命令包
 */
static void cias_ota_data_check_version(void)
{
    ota_pack.len0 = 0;
    ota_pack.len1 = 4;
    ota_pack.msg_type = MSG_TYPE_OTA_VERSION;
    uint16_t crc = crc16_ccitt(0, (uint8_t *)&ota_pack, 5);
    ota_pack.crc0 = crc / 256;
    ota_pack.crc1 = crc % 256; 
}

/**
 * @brief 构造OTA完成命令包
 */
static void cias_ota_data_finish(void)
{
    ota_pack.len0 = 0;
    ota_pack.len1 = 4;
    ota_pack.msg_type = MSG_TYPE_OTA_FINISH;
    uint16_t crc = crc16_ccitt(0, (uint8_t *)&ota_pack, 5);
    ota_pack.crc0 = crc / 256;
    ota_pack.crc1 = crc % 256; 
}

/**
 * @brief 发送OTA数据包
 * 
 * @return int 0表示成功，其他值表示失败
 */
int cias_ota_send_package(void)
{
    int payload_len = ota_pack.len0 * 256 + ota_pack.len1 - 4;
    
    // 清空发送缓冲区
    memset(ota_uart_send_data, 0, OTA_PACK_LENGTH + 8);
    
    // 复制包头
    memcpy(ota_uart_send_data, &ota_pack, 5);
    
    // 复制包数据
    if (payload_len != 0) {
        memcpy(&ota_uart_send_data[5], ota_pack.data, payload_len);
    }
    
    // 复制CRC和包尾
    memcpy(&ota_uart_send_data[5 + payload_len], (uint8_t *)&ota_pack.crc0, 3);
    
    ESP_LOGI(TAG, "send:[msg_type:0x%02x]", ota_pack.msg_type);
    
    // 发送数据
    int expected_len = payload_len + 8;

    // if(ota_pack.msg_type == MSG_TYPE_OTA_START)
    // {
    //     esp_log_write(ESP_LOG_INFO, TAG, "cias_ota_send_package(%d bytes):", expected_len);
    //     for (int i = 0; i < expected_len; i++) {
    //         esp_log_write(ESP_LOG_INFO, TAG, "%02X ", ota_uart_send_data[i]);
    //     }
    //     esp_log_write(ESP_LOG_INFO, TAG, "\n");
    // }

    int ret = cias_uart_send(ota_uart_send_data, expected_len);
    if (ret < 0) {
        ESP_LOGE(TAG, "Failed to send data via UART, error code: %d", ret);
        return -1;
    } else if (ret != expected_len) {
        ESP_LOGW(TAG, "UART sent incomplete data: expected %d bytes, sent %d bytes", expected_len, ret);
        return -1;
    } else {
        OTA_DEBUG_LOG("Successfully sent %d bytes via UART", ret);
    }
    
    return 0;
}

/**
 * @brief 验证OTA应答包
 * 
 * @param data 数据缓冲区
 * @param recv_msg_type 期望的消息类型
 * @return true 验证通过
 * @return false 验证失败
 */
static bool verify_ota_ack(uint8_t *data, const uint8_t recv_msg_type)
{
    // 检查包头
    if ((data[0] != MSG_HEAD_HIGH) || (data[1] != MSG_HEAD_LOW)) {
        ESP_LOGE(TAG, "Invalid packet header: 0x%02X 0x%02X", data[0], data[1]);
        return false;
    }
    
    // 检查消息类型
    if (data[4] != recv_msg_type) {
        ESP_LOGE(TAG, "Message type mismatch: expected 0x%02X, got 0x%02X", recv_msg_type, data[4]);
        return false;
    }
    
    // 计算CRC
    uint16_t crc = crc16_ccitt(0, data, data[3] + 1);
    
    // 与new_ota_project实现完全匹配
    data += (data[3] + 1);
    if ((data[0] != crc/256) || (data[1] != crc%256)) {
        ESP_LOGE(TAG, "CRC mismatch: calculated 0x%04X, received 0x%02X%02X", 
                crc, data[0], data[1]);
        return false;
    }
    
    ESP_LOGI(TAG, "CRC verification passed");
    return true;
}

/**
 * @brief 接收OTA应答
 * 
 * @param timeout_ms 超时时间(毫秒)
 * @param recv_msg_type 期望的消息类型
 * @param recv_payload_data 接收到的有效数据    10字节
 * @return true 成功接收应答
 * @return false 接收应答失败
 */
bool cias_ota_recv_ack(uint32_t timeout_ms, uint8_t recv_msg_type, uint8_t *recv_payload_data)
{
    uint8_t recv_buffer[128] = {0};
    int read_len = 0;
    
    uint32_t start_time = esp_timer_get_time() / 1000;
    uint32_t current_time;
    
    while (1) 
    {
        // 接收数据，使用较短的超时时间以便快速重试
        read_len = cias_uart_recv(recv_buffer, 128, 0);
        
        if (read_len > 0) {
            esp_log_write(ESP_LOG_INFO, TAG, "Received data (%d bytes):", read_len);
            if (DEBUG_LOG) {
                for (int i = 0; i < read_len && i < 16; i++) {
                    esp_log_write(ESP_LOG_INFO, TAG, "%02X ", recv_buffer[i]);
                }
                esp_log_write(ESP_LOG_INFO, TAG, "\n");
            }
            
            // 验证应答包
            if (!verify_ota_ack(recv_buffer, recv_msg_type)) {
                ESP_LOGW(TAG, "ACK verification failed, continuing to next attempt");
                continue;  // 验证失败，继续等待下一个数据包
            }
            
            // 验证成功，复制有效数据
            if (recv_payload_data != NULL) 
            {
                uint8_t data_len = recv_buffer[3] - 4;
                memcpy(recv_payload_data, &recv_buffer[5], data_len);
                ESP_LOGI(TAG, "Successfully received and verified ACK");
            }
            return true;
        }
        
        // 检查是否超时
        current_time = esp_timer_get_time() / 1000;
        if (current_time - start_time > timeout_ms) {
            ESP_LOGE(TAG, "Timeout waiting for response");
            return false;
        }
        
        // 短暂延时，减少CPU占用
        vTaskDelay(pdMS_TO_TICKS(5));  // 使用5ms延时，比原来的10ms更短，提高响应速度
    }
    
    return false;  // 理论上不会执行到这里
}

/**
 * @brief 发送进入OTA模式命令
 * 
 * @return true 成功
 * @return false 失败
 */
static bool enter_ota_mode(void)
{
    // 使用离在线进入OTA标准协议
    // uint8_t data[16] = {0xa5, 0xa5, 0x5a, 0x5a, 0x00, 0x00, 0x01, 0x05, 
    //                      0x00, 0x00, 0x00, 0x00, 0x78, 0x56, 0x34, 0x12};
	// uint8_t data[8] = {0xAA, 0x55, 0x00, 0x08, 0x00, 0x0c, 0xda, 0x95};

    ESP_LOGI(TAG, "Sending enter OTA mode command");
    // cias_uart_send(data, 8);
    extern void audio_hardware_write_enter_ota_mode(void);
    audio_hardware_write_enter_ota_mode();
    return true;
}

/**
 * @brief 检查从机版本
 * 
 * @return true 成功
 * @return false 失败
 */
bool cias_ota_check_version(void)
{
    uint8_t recv_payload_data[10];
    
    ESP_LOGI(TAG, "Checking slave version");
    
    // 构造查询版本命令包
    cias_ota_data_check_version();
    
    // 发送查询命令
    cias_ota_send_package();
    
    // 接收应答，使用版本检查专用超时值
    if (cias_ota_recv_ack(OTA_VERSION_CHECK_TIMEOUT_MS, MSG_TYPE_OTA_VERSION, recv_payload_data)) {
        ESP_LOGI(TAG, "Slave version: %d.%d.%d", 
                recv_payload_data[0], recv_payload_data[1], recv_payload_data[2]);
        return true;
    }
    
    ESP_LOGE(TAG, "Failed to get slave version");
    return false;
}

/**
 * @brief 完成OTA升级
 * 
 * @return true 成功
 * @return false 失败
 */
bool cias_ota_finish(void)
{
    uint8_t recv_payload_data[10];
    
    ESP_LOGI(TAG, "Finishing OTA update");
    
    // 构造OTA完成包
    cias_ota_data_finish();
    
    // 发送完成包
    cias_ota_send_package();
    
    // 接收应答，使用完成阶段专用超时值
    if (cias_ota_recv_ack(OTA_FINISH_TIMEOUT_MS, MSG_TYPE_OTA_FINISH, recv_payload_data)) {
            ESP_LOGI(TAG, "OTA update successful");
            return true;
    } else {
        ESP_LOGE(TAG, "No response to OTA finish");
    }
    
    return false;
}

/**
 * @brief 初始化OTA模块
 * 
 * @return true 初始化成功
 * @return false 初始化失败
 */
bool cias_ota_init(void)
{
    ESP_LOGI(TAG, "Initializing OTA protocol");
    
    // 初始化UART
    if (!cias_uart_init()) {
        ESP_LOGE(TAG, "Failed to cias_uart_init");
        return false;
    }
    
    // 初始化OTA数据包
    cias_ota_data_init();
    
    ESP_LOGI(TAG, "OTA protocol initialized");
    return true;
}

/**
 * @brief 结束OTA模块
 * 
 * @return true 成功
 * @return false 失败
 */
bool cias_ota_deinit(void)
{
    // 反初始化UART
    cias_uart_deinit();
    
    ESP_LOGI(TAG, "OTA protocol deinitialized");
    return true;
}


/**
 * @brief 构造OTA开始命令包
 * 
 * @param size 固件大小
 * @param version_info 版本信息
 * @return true 成功构造OTA开始包
 * @return false 构造OTA开始包失败
 */
static bool cias_ota_data_start(uint32_t size, const uint8_t *version_info)
{
    uint8_t version[3] = {1, 0, 0}; // 默认版本号
    
    ESP_LOGI(TAG, "Preparing OTA start command:");
    ESP_LOGI(TAG, "  Firmware size: %lu bytes", size);
    
    // 如果提供了版本信息，则使用它
    if (version_info != NULL) {
        version[0] = version_info[0];  // major
        version[1] = version_info[1];  // minor
        version[2] = version_info[2];  // patch
        ESP_LOGI(TAG, "  Using provided version: %d.%d.%d", version[0], version[1], version[2]);
    } else {
        ESP_LOGI(TAG, "  Using default version: %d.%d.%d", version[0], version[1], version[2]);
    }
    
    // 计算包数量
    pkg_count = size / OTA_PACK_LENGTH;
    if (size % OTA_PACK_LENGTH) {
        pkg_count++;
    }
    ESP_LOGI(TAG, "计算传输包数量: %lu", pkg_count);
    
    ESP_LOGI(TAG, "  Package size: %d bytes", OTA_PACK_LENGTH);
    
    // 设置OTA包头
    ota_pack.len0 = 0;
    ota_pack.len1 = 11;  // 4个字节固定包头 + 7个字节有效载荷
    ota_pack.msg_type = MSG_TYPE_OTA_START;
    
    // 清空有效载荷数据
    memset(ota_payload_data, 0, OTA_PACK_LENGTH + 2);
    
    // 填充版本号
    ota_payload_data[0] = version[0];  // major
    ota_payload_data[1] = version[1];  // minor
    ota_payload_data[2] = version[2];  // patch
    
    // 填充包数量
    ota_payload_data[3] = (pkg_count >> 8) & 0xFF;  // 高位
    ota_payload_data[4] = pkg_count & 0xFF;         // 低位
    
    // 填充包大小
    ota_payload_data[5] = (OTA_PACK_LENGTH >> 8) & 0xFF;  // 高位
    ota_payload_data[6] = OTA_PACK_LENGTH & 0xFF;         // 低位
    
    if (DEBUG_LOG) {
        ESP_LOGI(TAG, "Payload data:");
        ESP_LOGI(TAG, "  Version: %d.%d.%d", ota_payload_data[0], ota_payload_data[1], ota_payload_data[2]);
        ESP_LOGI(TAG, "  Package count: %d", (ota_payload_data[3] << 8) | ota_payload_data[4]);
        ESP_LOGI(TAG, "  Package size: %d", (ota_payload_data[5] << 8) | ota_payload_data[6]);
    }
    
    // 打印用于CRC计算的头部数据
    ESP_LOGI(TAG, "CRC calculation header data:");
    ESP_LOGI(TAG, "  Head: 0x%02X 0x%02X", ota_pack.head0, ota_pack.head1);
    ESP_LOGI(TAG, "  Length: 0x%02X 0x%02X", ota_pack.len0, ota_pack.len1);
    ESP_LOGI(TAG, "  Type: 0x%02X", ota_pack.msg_type);
    
    // 计算CRC（分两段计算）
    uint16_t crc1 = crc16_ccitt(0, (uint8_t *)&ota_pack, 5);
    ESP_LOGI(TAG, "  First CRC (header only): 0x%04X", crc1);
    
    uint16_t crc = crc16_ccitt(crc1, ota_payload_data, 7);
    ESP_LOGI(TAG, "  Final CRC: 0x%04X (0x%02X 0x%02X)", crc, crc / 256, crc % 256);
    
    ota_pack.crc0 = crc / 256;
    ota_pack.crc1 = crc % 256;
    
    return true;
}

/**
 * @brief 构造OTA数据传输包
 * 
 * @param data 数据缓冲区
 * @param size 数据大小
 * @param packet_id 数据包ID
 */
static void cias_ota_data_transport(const uint8_t *data, uint16_t size, uint16_t packet_id)
{
    OTA_DEBUG_LOG("  Creating data transport package for packet ID %d, size %d bytes", packet_id, size);
    
    ota_pack.len0 = (size + 6) / 256;  // 高位
    ota_pack.len1 = (size + 6) % 256;  // 低位
    ota_pack.msg_type = MSG_TYPE_OTA_DATA;
    
    // 设置包ID
    ota_pack.data[0] = (packet_id >> 8) & 0xFF;
    ota_pack.data[1] = packet_id & 0xFF;
    
    // 复制数据
    memcpy(&ota_pack.data[2], data, size);
    
    // 降低日志级别，减少输出量
    OTA_DEBUG_LOG("  Data transport CRC calculation:");
    OTA_DEBUG_LOG("  Length: 0x%02X 0x%02X (payload size: %d)", ota_pack.len0, ota_pack.len1, (ota_pack.len0 << 8 | ota_pack.len1) + 4);
    OTA_DEBUG_LOG("  Type: 0x%02X", ota_pack.msg_type);
    OTA_DEBUG_LOG("  Packet ID: 0x%02X 0x%02X (%d)", ota_pack.data[0], ota_pack.data[1], packet_id);
    
    // 计算CRC（两步计算）
    uint16_t crc = crc16_ccitt(0, (uint8_t *)&ota_pack, 5);
	crc = crc16_ccitt(crc, ota_payload_data, size + 2);  
	ota_pack.crc0 = crc / 256;
	ota_pack.crc1 = crc % 256;  //分两段计算crc,并转换为小端模式
    OTA_DEBUG_LOG("  Final CRC: 0x%04X (0x%02X 0x%02X)", crc, crc / 256, crc % 256);
}

/**
 * @brief HTTP事件处理函数
 */
static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    switch (evt->event_id) {
        case HTTP_EVENT_ERROR:
            ESP_LOGE(TAG, "HTTP_EVENT_ERROR");
            break;
        case HTTP_EVENT_ON_CONNECTED:
            ESP_LOGI(TAG, "HTTP_EVENT_ON_CONNECTED");
            break;
        case HTTP_EVENT_HEADER_SENT:
            OTA_DEBUG_LOG("HTTP_EVENT_HEADER_SENT");
            break;
        case HTTP_EVENT_ON_HEADER:
            // 只记录关键头部信息，减少日志量
            if (strcasecmp(evt->header_key, "Content-Length") == 0) {
                ESP_LOGI(TAG, "Content-Length: %s", evt->header_value);
            }
            break;
        case HTTP_EVENT_ON_DATA:
            // 减少数据接收日志，降低日志处理开销
            break;
        case HTTP_EVENT_ON_FINISH:
            ESP_LOGI(TAG, "HTTP_EVENT_ON_FINISH");
            break;
        case HTTP_EVENT_DISCONNECTED:
            ESP_LOGI(TAG, "HTTP_EVENT_DISCONNECTED");
            break;
        case HTTP_EVENT_REDIRECT:
            ESP_LOGI(TAG, "HTTP_EVENT_REDIRECT");
            break;
    }
    return ESP_OK;
}

/**
 * @brief 开始从URL下载并OTA升级过程，使用流式处理方式
 * 
 * @param firmware_url 固件下载URL (HTTP/HTTPS)
 * @return true 升级成功
 * @return false 升级失败
 */
bool cias_ota_start_update_from_url(const char *firmware_url)
{
    ESP_LOGI(TAG, "Starting OTA update from URL: %s", firmware_url);
    
    // 打印初始内存状态
    ESP_LOGI(TAG, "Initial free heap: %lu bytes", esp_get_free_heap_size());
    
    uint8_t* data_buffer = NULL;
    uint8_t* temp_buffer = NULL;
    esp_http_client_handle_t client = NULL;
    bool ret = false;
    
    // 优先尝试使用PSRAM分配缓冲区
    bool using_spiram = false;
    data_buffer = (uint8_t*)heap_caps_malloc(OTA_DATA_BUFFER_SIZE, MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    if (data_buffer != NULL) {
        using_spiram = true;
    } else {
        // 如果PSRAM不可用，使用普通堆内存
        data_buffer = (uint8_t*)qmsd_malloc(OTA_DATA_BUFFER_SIZE);
    }
    
    // 只在需要时才分配temp_buffer，节省内存
    temp_buffer = (uint8_t*)qmsd_malloc(1024); // 减小temp_buffer大小为1KB
    
    if(data_buffer == NULL || temp_buffer == NULL) 
    {
        ESP_LOGE(TAG, "Failed to allocate memory for data buffer");
        goto cleanup;
    }

    uint8_t version_info[3] = {1, 0, 0}; // 默认版本号
    bool version_extracted = false;
    uint32_t total_bytes_read = 0;
    uint16_t packet_id = 0;
    uint8_t recv_payload_data[10];
    
    // 检查参数
    if (firmware_url == NULL) 
    {
        ESP_LOGE(TAG, "Firmware URL is NULL");
        goto cleanup;
    }
    
    // 检查是否已初始化
    if (ota_pack.data == NULL) 
    {
        ESP_LOGE(TAG, "OTA not initialized");
        goto cleanup;
    }
    
    // 发送进入OTA模式命令
    if (!enter_ota_mode()) 
    {
        ESP_LOGE(TAG, "Failed to enter OTA mode");
        goto cleanup;
    }
#if 0
    // 检查从机版本
    if (!cias_ota_check_version()) {
        ESP_LOGE(TAG, "Failed to check slave version");
        goto cleanup;
    }
#endif
    vTaskDelay(1000 / portTICK_PERIOD_MS);
    
    // 处理HTTP/HTTPS URL
    esp_http_client_config_t config = 
    {
        .url = firmware_url,
        .event_handler = http_event_handler,
        .timeout_ms = HTTP_CONNECT_TIMEOUT_MS,  // 使用连接超时常量
        .buffer_size = 2048,  // 减小HTTP缓冲区大小
        .buffer_size_tx = 1024,  // 减小发送缓冲区大小
        .disable_auto_redirect = false,
        .keep_alive_enable = true,   
        .max_redirection_count = 5,       // 限制重定向次数
        .skip_cert_common_name_check = true,
        .crt_bundle_attach = NULL,
    };
    
    client = esp_http_client_init(&config);
    if (client == NULL) 
    {
        ESP_LOGE(TAG, "Failed to initialize HTTP client");
        goto cleanup;
    }

    // 设置HTTP头部，减少内存使用
    esp_http_client_set_header(client, "Connection", "close");
    esp_http_client_set_header(client, "Accept-Encoding", "identity");  // 禁用压缩
    
    // 打开HTTP连接
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) 
    {
        ESP_LOGE(TAG, "Failed to open HTTP connection: %s", esp_err_to_name(err));
        goto cleanup;
    }
    
    // 设置头部获取超时
    esp_http_client_set_timeout_ms(client, HTTP_HEADER_TIMEOUT_MS);
    
    // 获取内容长度
    file_size = esp_http_client_fetch_headers(client);
    if (file_size <= 0) 
    {
        ESP_LOGE(TAG, "Failed to get firmware size from HTTP headers");
        goto cleanup;
    }
    
    // 恢复为普通读取超时
    esp_http_client_set_timeout_ms(client, HTTP_READ_TIMEOUT_MS);
    
    ESP_LOGI(TAG, "Firmware size from HTTP: %lu bytes", file_size);

    // 计算实际需要传输的固件大小（减去无效头部）
    uint32_t actual_firmware_size = file_size - OTA_INVALID_HEAD_LENGTH;
    if (actual_firmware_size <= 0) 
    {
        ESP_LOGE(TAG, "Invalid firmware size after removing header");
        goto cleanup;
    }

    // 跳过无效的头部数据 - 使用较小的buffer避免内存消耗
    uint32_t bytes_to_skip = OTA_INVALID_HEAD_LENGTH;
    while (bytes_to_skip > 0) 
    {
        uint32_t skip_size = bytes_to_skip > 1024 ? 1024 : bytes_to_skip;
        int read_len = esp_http_client_read(client, (char *)temp_buffer, skip_size);
        if (read_len <= 0) 
        {
            ESP_LOGE(TAG, "Failed to skip invalid header data");
            goto cleanup;
        }
        bytes_to_skip -= read_len;
        
        // 检查内存状况
        check_memory("skipping_header");
        
        // 暂停一下，让其他任务有机会运行
        if (bytes_to_skip > 10000) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    ESP_LOGI(TAG, "Skipped %d bytes of invalid header data", OTA_INVALID_HEAD_LENGTH);

    // 尝试从固件中提取版本信息
    int bytes_read = 0;
    if (actual_firmware_size > 0x90 + 3) 
    {
        // 读取足够的数据以包含版本信息区域
        bytes_read = esp_http_client_read(client, (char *)data_buffer, OTA_PACK_LENGTH); 
        
        if (bytes_read > 0x90 + 4) { // 确保读取了足够的数据
            // 从固件数据中提取版本信息
            version_info[0] = data_buffer[0x90 + 2]; // major
            version_info[1] = data_buffer[0x90 + 1]; // minor
            version_info[2] = data_buffer[0x90];     // patch
            
            // 验证版本号是否合理（避免全0或全FF的情况）
            if ((version_info[0] == 0 && version_info[1] == 0 && version_info[2] == 0) ||
                (version_info[0] == 0xFF && version_info[1] == 0xFF && version_info[2] == 0xFF)) {
                ESP_LOGW(TAG, "Invalid version info detected, using default version");
                version_extracted = false;
            } else {
                version_extracted = true;
                ESP_LOGI(TAG, "成功从网络固件提取版本号: %d.%d.%d", 
                         version_info[0], version_info[1], version_info[2]);
            }
        } else {
            ESP_LOGW(TAG, "无法读取足够的数据提取版本号，使用默认版本");
        }
    } else {
        ESP_LOGW(TAG, "固件大小不足以包含版本信息，使用默认版本");
    }
    
    // 计算包数量
    pkg_count = actual_firmware_size / OTA_PACK_LENGTH;
    if (actual_firmware_size % OTA_PACK_LENGTH) 
    {
        pkg_count++;
    }
    ESP_LOGI(TAG, "计算传输包数量: %lu", pkg_count);
    
    // 发送OTA开始命令 - 传入版本信息和实际固件大小
    if (!cias_ota_data_start(actual_firmware_size, version_extracted ? version_info : NULL)) 
    {
        ESP_LOGE(TAG, "Failed to prepare OTA start command");
        goto cleanup;
    }
    
    int retry_count = OTA_MAX_RETRIES;
    bool start_success = false;

    while(retry_count-- && !start_success) 
    {
        if (cias_ota_send_package() != 0) 
        {
            ESP_LOGW(TAG, "Failed to send OTA start command, retrying... (%d attempts left)", retry_count);
            if (retry_count <= 0) {
                ESP_LOGE(TAG, "Failed to send OTA start command after multiple attempts");
                goto cleanup;
            }
            vTaskDelay(pdMS_TO_TICKS(OTA_RETRY_INTERVAL_MS));
            continue;
        }
        
        // 接收开始应答
        if (cias_ota_recv_ack(OTA_RECV_TIMEOUT_MS, MSG_TYPE_OTA_START, recv_payload_data)) {
            start_success = true;
            ESP_LOGI(TAG, "OTA start command acknowledged successfully");
            break;
        } else {
            ESP_LOGW(TAG, "Failed to receive OTA start ACK, retrying... (%d attempts left)", retry_count);
        }
    }
    
    if (!start_success) 
    {
        ESP_LOGE(TAG, "Failed to start OTA after %d attempts", OTA_MAX_RETRIES);
        goto cleanup;
    }
    
    // 发送第一包数据
    cias_ota_data_transport(data_buffer, bytes_read, packet_id);
    if (cias_ota_send_package() != 0) 
    {
        ESP_LOGE(TAG, "Failed to send first OTA data package");
        goto cleanup;
    }
    
    // 接收数据包应答
    if (!cias_ota_recv_ack(OTA_RECV_TIMEOUT_MS, MSG_TYPE_OTA_DATA, recv_payload_data)) 
    {
        //重新发一次
        cias_ota_data_transport(data_buffer, bytes_read, packet_id);
        if (cias_ota_send_package() != 0) 
        {
            ESP_LOGE(TAG, "Failed to send first OTA data package");
            goto cleanup;
        }
        if (!cias_ota_recv_ack(OTA_RECV_TIMEOUT_MS, MSG_TYPE_OTA_DATA, recv_payload_data)) 
        {
            ESP_LOGE(TAG, "Failed to receive first OTA data ACK");
            goto cleanup;
        }
    }
    
    // 检查应答状态和数据包ID
    if ((recv_payload_data[0] != 1) || 
        (recv_payload_data[1] != packet_id/256) || 
        (recv_payload_data[2] != packet_id%256)) 
    {
        ESP_LOGE(TAG, "First OTA data ACK error: status=%d, expected packet_id=%d, got=%d", 
                 recv_payload_data[0], packet_id, 
                 (recv_payload_data[1] * 256) + recv_payload_data[2]);
        goto cleanup;
    }
    
    // 更新包ID和已读取字节数
    packet_id = (recv_payload_data[3] * 256) + recv_payload_data[4];
    total_bytes_read = bytes_read;
    
    ESP_LOGI(TAG, "First packet sent successfully, next packet ID: %d", packet_id);
    
    // 打印进度
    ESP_LOGI(TAG, "Starting firmware download and transfer...");
    ESP_LOGI(TAG, "Actual firmware size: %lu bytes, total packages: %lu", 
            actual_firmware_size, pkg_count);
    
    // 添加下载超时机制
    uint32_t download_start_time = esp_timer_get_time() / 1000;
    uint32_t download_timeout_ms = HTTP_DOWNLOAD_TIMEOUT_MS; // 使用下载超时常量
    uint32_t last_progress_time = download_start_time;
    uint32_t current_time;
    uint32_t last_memory_check_time = download_start_time;
    
    // 使用包计数而不是字节数作为循环条件
    while (packet_id < pkg_count) 
    {
        // 检查是否超时
        current_time = esp_timer_get_time() / 1000;
        if (current_time - download_start_time > download_timeout_ms) 
        {
            ESP_LOGE(TAG, "Download timeout after %lu ms", download_timeout_ms);
            goto cleanup;
        }
        
        // 每30秒打印一次当前状态和内存使用情况
        if (current_time - last_progress_time > 30000) 
        {
            ESP_LOGI(TAG, "Download status: package %d/%lu (%.1f%%), free heap: %lu bytes", 
                     packet_id, pkg_count, 
                     (float)packet_id * 100 / pkg_count,
                     esp_get_free_heap_size());
            last_progress_time = current_time;
        }
        
        // 每10秒检查一次内存状况
        if (current_time - last_memory_check_time > 10000) {
            check_memory("download_loop");
            last_memory_check_time = current_time;
            
            // 如果内存不足，暂停一下让其他任务释放资源
            if (esp_get_free_heap_size() < 15000) {
                ESP_LOGW(TAG, "Low memory detected, pausing briefly");
                vTaskDelay(pdMS_TO_TICKS(100));
            }
        }
        
        // 从HTTP下载数据
        bytes_read = esp_http_client_read(client, (char *)data_buffer, OTA_PACK_LENGTH);
        
        if (bytes_read <= 0) 
        {
            if (bytes_read == 0) 
            {
                // 读取完成，检查是否真的下载完毕
                ESP_LOGI(TAG, "HTTP read returned 0 bytes, download might be complete");
                ESP_LOGI(TAG, "Downloaded packages: %d/%lu (%.1f%%)", 
                         packet_id, pkg_count, 
                         (float)packet_id * 100 / pkg_count);
                
                // 如果已下载超过95%的数据，认为下载完成
                if (packet_id >= pkg_count * 0.95) 
                {
                    ESP_LOGW(TAG, "Downloaded more than 95%% of expected packages, considering complete");
                    break;
                }
                
                // 否则等待更多数据
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            
            ESP_LOGE(TAG, "HTTP read error: %d", bytes_read);
            goto cleanup;
        }
        
        // 构造数据包
        cias_ota_data_transport(data_buffer, bytes_read, packet_id);
        
        // 发送数据包
        if (cias_ota_send_package() != 0) 
        {
            ESP_LOGE(TAG, "Failed to send OTA data package");
            goto cleanup;
        }
        
        // 接收数据包应答
        if (!cias_ota_recv_ack(OTA_RECV_TIMEOUT_MS, MSG_TYPE_OTA_DATA, recv_payload_data)) 
        {
            ESP_LOGE(TAG, "Failed to receive OTA data ACK for packet %d", packet_id);
            
            // 重试一次发送
            ESP_LOGI(TAG, "Retrying to send package %d", packet_id);
            if (cias_ota_send_package() != 0) 
            {
                ESP_LOGE(TAG, "Failed to resend OTA data package");
                goto cleanup;
            }
            // 再次尝试接收应答
            if (!cias_ota_recv_ack(OTA_RECV_TIMEOUT_MS, MSG_TYPE_OTA_DATA, recv_payload_data)) 
            {
                ESP_LOGE(TAG, "Failed to receive OTA data ACK after retry");
                goto cleanup;
            }
        }
        
        // 检查应答状态和数据包ID
        if ((recv_payload_data[0] != 1) || 
            (recv_payload_data[1] != packet_id/256) || 
            (recv_payload_data[2] != packet_id%256)) 
        {
            ESP_LOGE(TAG, "OTA data ACK error: status=%d, expected packet_id=%d, got=%d", 
                     recv_payload_data[0], packet_id, 
                     (recv_payload_data[1] * 256) + recv_payload_data[2]);
            goto cleanup;
        }
        
        // 更新包ID和已读取字节数 - 从ACK中获取下一个包ID
        packet_id = (recv_payload_data[3] * 256) + recv_payload_data[4];
        OTA_DEBUG_LOG("Next packet ID from device: %d", packet_id);
        
        total_bytes_read += bytes_read;
        
        // 打印进度 - 减少进度日志，只打印10%的倍数
        if (packet_id % (pkg_count / 10 + 1) == 0) 
        {
            ESP_LOGI(TAG, "OTA progress: %.1f%% (%d/%lu packages, %lu bytes)", 
                    (float)packet_id * 100 / pkg_count,
                    packet_id, pkg_count, total_bytes_read);
        }
        
        // 检查下一个包ID是否需要重新定位
        if (packet_id != total_bytes_read / OTA_PACK_LENGTH) 
        {
            ESP_LOGI(TAG, "Next packet ID %d is not sequential (expected %lu)", 
                    packet_id, total_bytes_read / OTA_PACK_LENGTH);
            
            // 释放旧的HTTP客户端资源
            if (client != NULL) {
                esp_http_client_close(client);
                esp_http_client_cleanup(client);
                client = NULL;
            }
            
            // 允许系统执行其他任务，释放资源
            vTaskDelay(pdMS_TO_TICKS(100));
            
            // 检查内存状况
            check_memory("reconnect_http");
            
            // 重新初始化HTTP客户端
            client = esp_http_client_init(&config);
            if (client == NULL) 
            {
                ESP_LOGE(TAG, "Failed to reinitialize HTTP client");
                goto cleanup;
            }
            
            // 计算所需的HTTP Range偏移量
            uint32_t seek_offset = OTA_INVALID_HEAD_LENGTH + (packet_id * OTA_PACK_LENGTH);
            
            // 设置HTTP Range头，从偏移量开始
            char range_header[64];
            snprintf(range_header, sizeof(range_header), "bytes=%lu-", seek_offset);
            esp_http_client_set_header(client, "Range", range_header);
            esp_http_client_set_header(client, "Connection", "close");
            esp_http_client_set_header(client, "Accept-Encoding", "identity");
            
            ESP_LOGI(TAG, "Setting HTTP Range: %s", range_header);
            
            // 使用重连专用超时
            esp_http_client_set_timeout_ms(client, HTTP_RECONNECT_TIMEOUT_MS);
            
            // 重新打开HTTP连接
            err = esp_http_client_open(client, 0);
            if (err != ESP_OK) 
            {
                ESP_LOGE(TAG, "Failed to reopen HTTP connection: %s", esp_err_to_name(err));
                goto cleanup;
            }
            
            // 获取新的内容长度
            int content_length = esp_http_client_fetch_headers(client);
            if (content_length < 0) {
                ESP_LOGW(TAG, "Failed to get content length after seeking, but continuing");
            } else {
                ESP_LOGI(TAG, "Content length after seeking: %d", content_length);
            }

            // 更新total_bytes_read以匹配新的偏移位置
            total_bytes_read = packet_id * OTA_PACK_LENGTH;
            ESP_LOGI(TAG, "Updated total_bytes_read to %lu bytes (packet_id=%d, OTA_PACK_LENGTH=%d)",
                     total_bytes_read, packet_id, OTA_PACK_LENGTH);
        }
        
        // 短暂延时，避免发送过快，也给其他任务运行的机会
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    
    ESP_LOGI(TAG, "Download loop exited: packet_id=%d, pkg_count=%lu, total_bytes_read=%lu", 
            packet_id, pkg_count, total_bytes_read);
    
    // 关闭HTTP连接并释放资源
    if (client != NULL) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        client = NULL;
    }
    
    ESP_LOGI(TAG, "Firmware transfer completed: %lu bytes sent in %d packets", 
             total_bytes_read, packet_id);
    
    // 发送OTA完成命令
    if (!cias_ota_finish()) 
    {
        ESP_LOGE(TAG, "Failed to finish OTA update");
        goto cleanup;
    }
    
    ESP_LOGI(TAG, "OTA update completed successfully");
    ret = true;
    
    // 在cleanup标签之前添加内存检查
    ESP_LOGI(TAG, "Free heap before cleanup: %lu", esp_get_free_heap_size());
    
cleanup:
    // 统一资源释放
    if (client != NULL) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        client = NULL;
    }
    
    if (data_buffer != NULL) {
        if (using_spiram) {
            heap_caps_free(data_buffer);
        } else {
            qmsd_free(data_buffer);
        }
        data_buffer = NULL;
    }
    
    if (temp_buffer != NULL) 
    {
        qmsd_free(temp_buffer);
        temp_buffer = NULL;
    }
    
    ESP_LOGI(TAG, "Free heap after cleanup: %lu", esp_get_free_heap_size());
    
    return ret;
} 