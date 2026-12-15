#ifndef __CIAS_OTA_CONFIG_H__
#define __CIAS_OTA_CONFIG_H__

#include <stdint.h>
#include <stdbool.h>
#include "esp_log.h"

// 日志和调试配置
#define DEBUG_LOG 1  // 减少调试日志输出，节省内存
#define OTA_TAG "CIAS_OTA"

// OTA固件头部和数据包配置
#define OTA_INVALID_HEAD_LENGTH        0x8000              // OTA时只需要从0x8000开始取数据，前面是boot等无效信息
#define OTA_UART_BAUDRATE              921600              // UART波特率，根据需要调整
#define OTA_PACK_LENGTH                4096                // 每包有效数据长度 (不可修改)

// OTA数据传输配置 - 保持缓冲区与包长度一致
#define OTA_DATA_BUFFER_SIZE           OTA_PACK_LENGTH     // OTA数据缓冲区大小
#define OTA_DATA_PACKAGE_SIZE          OTA_PACK_LENGTH     // 单次数据包最大大小，设为与OTA_PACK_LENGTH相同

// HTTP下载配置
#define HTTP_OTA_TIMEOUT_MS            60000               // HTTP OTA总超时时间 (60秒)，仅作为全局保底超时

// 添加分段超时机制 - 为不同阶段设置不同的超时值
#define HTTP_CONNECT_TIMEOUT_MS        15000               // HTTP连接超时 (15秒)
#define HTTP_HEADER_TIMEOUT_MS         10000               // HTTP头部接收超时 (10秒)
#define HTTP_DOWNLOAD_TIMEOUT_MS       600000              // HTTP下载超时 (10分钟)
#define HTTP_READ_TIMEOUT_MS           15000               // 单次数据读取超时 (15秒)
#define HTTP_RECONNECT_TIMEOUT_MS      30000               // HTTP重连超时 (30秒)

#define HTTP_BUFFER_SIZE               2048                // HTTP客户端缓冲区大小
#define HTTP_RETRY_COUNT               3                   // HTTP操作重试次数

// OTA阶段超时配置
#define OTA_FINISH_TIMEOUT_MS          15000               // OTA完成命令超时 (15秒)
#define OTA_VERSION_CHECK_TIMEOUT_MS   8000                // 版本检查超时 (8秒)

// 内存管理
#define MIN_HEAP_FOR_OTA               40000               // OTA操作所需最小可用内存 (40KB)
#define MIN_HEAP_FOR_HTTP              20000               // HTTP操作所需最小内存 (20KB)
#define MIN_HEAP_WARNING               15000               // 低内存警告阈值 (15KB)

// OTA协议消息类型
#define MSG_HEAD_HIGH                  0xA5
#define MSG_HEAD_LOW                   0x0F
#define MSG_TAIL                       0xFF
#define MSG_TYPE_OTA_VERSION           0xA0
#define MSG_TYPE_OTA_START             0xA1
#define MSG_TYPE_OTA_DATA              0xA2                // 数据传输消息类型
#define MSG_TYPE_OTA_FIRMWARE          0xA2                // 与MSG_TYPE_OTA_DATA相同，保持兼容性
#define MSG_TYPE_OTA_FINISH            0xA3
#define MSG_TYPE_OTA_REQUEST           0xA4

// OTA包接收超时时间
#define OTA_RECV_TIMEOUT_MS            5000                // 减少接收超时，改为5秒
#define OTA_RETRY_INTERVAL_MS          100                 // 重试间隔时间
#define OTA_MAX_RETRIES                3                   // 最大重试次数

// 传输包解析结构类型，用于构造和解包
#pragma pack(1)
typedef struct {
    uint8_t head0;
    uint8_t head1;
    uint8_t len0;
    uint8_t len1;
    uint8_t msg_type;
    uint8_t *data;
    uint8_t crc0;
    uint8_t crc1;
    uint8_t tail;
} cias_ota_pack_t;
#pragma pack()

// 函数声明
bool cias_ota_finish(void);
int cias_ota_send_package(void);
bool cias_ota_recv_ack(uint32_t timeout_ms, uint8_t recv_msg_type, uint8_t *recv_payload_data);

#endif 