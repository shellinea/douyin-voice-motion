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
#include "esp_crt_bundle.h"
#include "mbedtls/sha256.h"
#include "d1306_packets.h"

static const char *TAG = "CIAS_OTA";


static uint32_t pkg_count;

static cias_ota_pack_t ota_pack;
static uint8_t ota_payload_data[OTA_PACK_LENGTH + 2];
static uint8_t ota_uart_send_data[sizeof ota_payload_data + 8];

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
    if (payload_len < 0 || (size_t)payload_len > sizeof ota_payload_data) return -1;
    memset(ota_uart_send_data, 0, sizeof ota_uart_send_data);
    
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
            if (read_len < 8 || recv_buffer[2] != 0 || recv_buffer[3] < 4 ||
                recv_buffer[3] > 14 || read_len != recv_buffer[3] + 4 ||
                (recv_msg_type == MSG_TYPE_OTA_DATA && recv_buffer[3] < 9) ||
                (recv_msg_type == MSG_TYPE_OTA_VERSION && recv_buffer[3] < 7) ||
                !verify_ota_ack(recv_buffer, recv_msg_type)) {
                if (esp_timer_get_time() / 1000 - start_time > timeout_ms) return false;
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
    uint8_t recv_payload_data[10] = {0};
    
    ESP_LOGI(TAG, "Finishing OTA update");
    
    // 构造OTA完成包
    cias_ota_data_finish();
    
    // 发送完成包
    if (cias_ota_send_package() != 0) return false;
    
    // 接收应答，使用完成阶段专用超时值
    if (cias_ota_recv_ack(OTA_FINISH_TIMEOUT_MS, MSG_TYPE_OTA_FINISH, recv_payload_data) &&
        recv_payload_data[0] == 1) {
            ESP_LOGI(TAG, "OTA update successful");
            return true;
    } else {
        ESP_LOGE(TAG, "Missing or negative OTA finish ACK");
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

typedef struct {
    esp_http_client_handle_t client;
    const char *url;
    uint32_t cursor;
} ota_stream_t;

static void stream_close(ota_stream_t *s)
{
    if (s->client) esp_http_client_cleanup(s->client);
    s->client = NULL;
}

static bool stream_open(ota_stream_t *s, uint32_t offset)
{
    stream_close(s);
    esp_http_client_config_t cfg = {
        .url = s->url, .timeout_ms = HTTP_READ_TIMEOUT_MS,
        .buffer_size = HTTP_BUFFER_SIZE, .crt_bundle_attach = esp_crt_bundle_attach,
    };
    s->client = esp_http_client_init(&cfg);
    if (!s->client) return false;
    char range[32];
    snprintf(range, sizeof range, "bytes=%lu-", (unsigned long)offset);
    if (esp_http_client_set_header(s->client, "Accept-Encoding", "identity") != ESP_OK ||
        esp_http_client_set_header(s->client, "Range", range) != ESP_OK ||
        esp_http_client_open(s->client, 0) != ESP_OK) return false;
    int64_t length = esp_http_client_fetch_headers(s->client);
    int status = esp_http_client_get_status_code(s->client);
    if (status != 206 || length != D1306_IMAGE_SIZE - offset) {
        ESP_LOGE(TAG, "Bad OTA range %s: HTTP %d, length %lld", range, status, (long long)length);
        return false;
    }
    s->cursor = offset;
    return true;
}

// Reuse the connection for sequential packets. The D1306 may skip partitions
// or request an earlier block; a short read must never advance the packet ID.
static bool stream_packet(ota_stream_t *s, uint16_t id, uint8_t *buffer, size_t count)
{
    if (id >= sizeof packet_sha256 / sizeof packet_sha256[0]) return false;
    const uint32_t offset = OTA_INVALID_HEAD_LENGTH + (uint32_t)id * OTA_PACK_LENGTH;
    for (int attempt = 0; attempt < HTTP_RETRY_COUNT; ++attempt) {
        if ((s->client && s->cursor == offset) || stream_open(s, offset)) {
            size_t used = 0;
            while (used < count) {
                int n = esp_http_client_read(s->client, (char *)buffer + used, count - used);
                if (n <= 0) break;
                used += n;
            }
            if (used == count) {
                uint8_t digest[32];
                if (mbedtls_sha256(buffer, count, digest, 0) != 0 ||
                    memcmp(digest, packet_sha256[id], sizeof digest)) {
                    ESP_LOGE(TAG, "SHA256 mismatch for D1306 packet %u", id);
                    return false;
                }
                s->cursor = offset + count;
                return true;
            }
        }
        stream_close(s);
        ESP_LOGW(TAG, "D1306 download interrupted at packet %u (attempt %d)", id, attempt + 1);
    }
    return false;
}

bool cias_ota_start_update_from_url(const char *firmware_url)
{
    if (!firmware_url || strncmp(firmware_url, "https://", 8) || !ota_pack.data) return false;
    const uint32_t payload_size = D1306_IMAGE_SIZE - OTA_INVALID_HEAD_LENGTH;
    const uint32_t packets = (payload_size + OTA_PACK_LENGTH - 1) / OTA_PACK_LENGTH;
    ota_stream_t stream = {.url = firmware_url};
    uint8_t *buffer = qmsd_malloc(OTA_PACK_LENGTH);
    if (!buffer) return false;
    bool ok = false;
    // Verify the first payload packet before switching away from normal audio.
    if (!stream_packet(&stream, 0, buffer, OTA_PACK_LENGTH)) goto done;
    uint8_t version[3] = {buffer[0x92], buffer[0x91], buffer[0x90]};
    cias_uart_set_ota_flag(true);
    cias_uart_clear_buffer();
    if (!enter_ota_mode()) goto done;
    vTaskDelay(pdMS_TO_TICKS(1000));

    pkg_count = packets;
    if (!cias_ota_data_start(payload_size, version)) goto done;
    uint8_t ack[10];
    bool acknowledged = false;
    for (int retry = 0; retry < OTA_MAX_RETRIES; ++retry) {
        if (cias_ota_send_package() == 0 &&
            cias_ota_recv_ack(OTA_RECV_TIMEOUT_MS, MSG_TYPE_OTA_START, ack)) {
            acknowledged = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(OTA_RETRY_INTERVAL_MS));
    }
    if (!acknowledged) goto done;
    uint16_t id = 0;
    uint32_t sent = 0;
    int64_t started = esp_timer_get_time();
    while (id < packets) {
        if (esp_timer_get_time() - started > 600000000LL) goto done;
        if (++sent > packets * 2 + 32) {
            ESP_LOGE(TAG, "Stream transfer did not converge");
            goto done;
        }
        uint32_t offset = (uint32_t)id * OTA_PACK_LENGTH;
        size_t count = payload_size - offset;
        if (count > OTA_PACK_LENGTH) count = OTA_PACK_LENGTH;
        if (sent > 1 && !stream_packet(&stream, id, buffer, count))
            goto done;
        cias_ota_data_transport(buffer, count, id);
        acknowledged = false;
        for (int retry = 0; retry < OTA_MAX_RETRIES; ++retry) {
            if (cias_ota_send_package() == 0 &&
                cias_ota_recv_ack(OTA_RECV_TIMEOUT_MS, MSG_TYPE_OTA_DATA, ack)) {
                acknowledged = true;
                break;
            }
        }
        if (!acknowledged || ack[0] != 1 || ((uint16_t)ack[1] << 8 | ack[2]) != id) {
            ESP_LOGE(TAG, "Streamed packet %u rejected or timed out", id);
            goto done;
        }
        uint16_t next = (uint16_t)ack[3] << 8 | ack[4];
        // D1306 get_ota_partition_status returns count + 1 when no
        // partitions remain, including after a partially completed upgrade.
        if (next == packets + 1U) {
            ESP_LOGI(TAG, "D1306 OTA complete marker %u (count %lu)", next, packets);
            break;
        }
        if (next > packets) {
            ESP_LOGE(TAG, "Invalid OTA next packet %u (count %lu)", next, packets);
            goto done;
        }
        id = next;
        if (id % 50 == 0 || id == packets)
            ESP_LOGI(TAG, "Streamed firmware transfer: next packet %u/%lu", id, packets);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ok = cias_ota_finish();
    if (ok) ESP_LOGI(TAG, "Streamed firmware OTA update successful");
done:
    stream_close(&stream);
    qmsd_free(buffer);
    return ok;
}
