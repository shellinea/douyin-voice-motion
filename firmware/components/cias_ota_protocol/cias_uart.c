#include "cias_uart.h"
#include "cias_ota_config.h"
#include <inttypes.h>

static const char *TAG = "CIAS_UART";

// 从cias_ota_config.h导入的OTA协议定义
#define MSG_HEAD_HIGH                       0xA5
#define MSG_HEAD_LOW                        0x0F
#define MSG_TAIL                            0xFF

// UART variables
static SemaphoreHandle_t uart_sem = NULL;
static uint8_t *rx_buffer = NULL;   // 接收缓冲区 128 字节
static size_t total_received = 0;  // 记录已接收的总字节数
static bool d1306_sys_uart_ota_flag = false;  // 系统OTA标志 true: 系统OTA false: 非系统OTA
extern bool d1306_ota_flag;

// 添加一个宏用于验证指针
#define UART_CHECK_POINTER(ptr, ret_val) do { \
    if ((ptr) == NULL) { \
        ESP_LOGE(TAG, "Invalid pointer: %s", #ptr); \
        return (ret_val); \
    } \
} while(0)

void cias_uart_set_ota_flag(bool flag)
{
    d1306_sys_uart_ota_flag = flag;
    d1306_ota_flag = d1306_sys_uart_ota_flag;
}

bool cias_uart_get_ota_flag(void)
{
    return d1306_sys_uart_ota_flag;
}

/**
 * @brief 初始化OTA串口
 * 
 * @return bool 成功返回true，失败返回false
 */
bool cias_uart_init(void)
{
    // 检查是否已经初始化，避免重复分配内存
    if (rx_buffer != NULL) {
        ESP_LOGW(TAG, "UART already initialized, deinitializing first");
        cias_uart_deinit();
    }
    
    // 分配接收缓冲区
    rx_buffer = (uint8_t *)malloc(UART_RCV_BUF_SIZE);
    if (rx_buffer == NULL) {
        ESP_LOGE(TAG, "Failed to allocate rx buffer");
        return false;
    }
    
    // 初始化缓冲区
    memset(rx_buffer, 0, UART_RCV_BUF_SIZE);
    
    // 创建信号量
    uart_sem = xSemaphoreCreateBinary();
    if (uart_sem == NULL) {
        ESP_LOGE(TAG, "Failed to create semaphore");
        free(rx_buffer);
        rx_buffer = NULL;
        return false;
    }

    // 初始化计数器
    total_received = 0;

    ESP_LOGI(TAG, "UART initialized with %d byte buffer", UART_RCV_BUF_SIZE);
    return true;
}

void cias_uart_give_semaphore(void)
{
    if (uart_sem != NULL) {
        xSemaphoreGive(uart_sem);
    } else {
        ESP_LOGW(TAG, "Semaphore not initialized");
    }
}

void cias_uart_memcpy_buffer(uint8_t *data, size_t len)
{
    // 校验参数
    if (data == NULL || len == 0) {
        ESP_LOGE(TAG, "Invalid data pointer or length");
        return;
    }
    
    // 检查rx_buffer是否已初始化
    if (rx_buffer == NULL) {
        ESP_LOGE(TAG, "RX buffer not initialized");
        return;
    }
    
    // 检查长度是否超出缓冲区
    if (len > UART_RCV_BUF_SIZE) {
        ESP_LOGW(TAG, "Data length %d exceeds buffer size %d, truncating", len, UART_RCV_BUF_SIZE);
        len = UART_RCV_BUF_SIZE;
    }
    
    // 复制数据
    memcpy(rx_buffer, data, len);
    total_received = len;
    
    // 记录调试信息
    ESP_LOGD(TAG, "Copied %d bytes to UART buffer", len);
}

/**
 * @brief 通过串口发送数据
 * 
 * @param data 数据缓冲区
 * @param len 数据长度
 * @return int 实际发送的数据长度，失败返回-1
 */
int cias_uart_send(const uint8_t *data, size_t len)
{
    // 校验参数
    UART_CHECK_POINTER(data, -1);
    
    if (len == 0) {
        ESP_LOGE(TAG, "Invalid data length: %d", len);
        return -1;
    }

    // 发送数据，添加重试逻辑
    int sent_bytes = 0;
    int retry_count = 0;
    const int max_retries = 3;
    
    // 获取外部串口发送函数
    extern int protocol_write_bytes_for_ota(const uint8_t* frame, uint32_t len);
    
    // 重试循环
    while (retry_count < max_retries) {
        sent_bytes = protocol_write_bytes_for_ota(data, len);
        if (sent_bytes > 0) {
            break; // 发送成功
        }
        
        ESP_LOGW(TAG, "Failed to send data, retry %d/%d", retry_count + 1, max_retries);
        retry_count++;
        vTaskDelay(pdMS_TO_TICKS(10 * (1 << retry_count))); // 指数退避
    }
    
    if (sent_bytes <= 0) {
        ESP_LOGE(TAG, "Failed to write to UART after %d retries, error: %d", max_retries, sent_bytes);
        return -1;
    }

    return sent_bytes;
}

/**
 * @brief 从串口接收数据
 * 
 * @param data 数据缓冲区
 * @param max_len 缓冲区最大长度
 * @param timeout_ms 超时时间(毫秒)
 * @return int 实际接收的数据长度，超时或错误返回0，参数错误返回-1
 */
int cias_uart_recv(uint8_t *data, size_t max_len, uint32_t timeout_ms)
{
    // 校验参数
    UART_CHECK_POINTER(data, -1);
    
    if (max_len == 0) 
    {
        ESP_LOGE(TAG, "Invalid buffer length: %d", max_len);
        return -1;
    }
    
    // 检查rx_buffer和信号量是否初始化
    if (rx_buffer == NULL || uart_sem == NULL) {
        ESP_LOGE(TAG, "UART not properly initialized");
        return -1;
    }
    
    // 使用较短的超时时间，以便能够快速检查是否有新数据
    if (xSemaphoreTake(uart_sem, pdMS_TO_TICKS(timeout_ms)) == pdTRUE) 
    {
        // 检查缓冲区中是否包含有效数据 - 保存当前值防止被其他线程修改
        size_t current_received = total_received;
        
        if (current_received == 0) 
        {
            ESP_LOGE(TAG, "No valid data in buffer (semaphore was given but total_received is 0)");
            return 0;
        }
        
        // 复制数据
        size_t copy_len = (current_received > max_len) ? max_len : current_received;
        memcpy(data, rx_buffer, copy_len);
        
        ESP_LOGD(TAG, "Received %d bytes of data", copy_len);
        
        return copy_len;
    }

    // 超时返回0
    return 0;
}

/**
 * @brief 反初始化OTA串口
 */
void cias_uart_deinit(void)
{
    // 释放信号量
    if (uart_sem != NULL) {
        vSemaphoreDelete(uart_sem);
        uart_sem = NULL;
    }
    
    // 释放接收缓冲区
    if (rx_buffer != NULL) {
        free(rx_buffer);
        rx_buffer = NULL;
    }
    
    // 重置状态
    total_received = 0;
    
    ESP_LOGI(TAG, "UART deinitialized");
}

/**
 * @brief 主动清空接收缓冲区
 */
void cias_uart_clear_buffer(void)
{
    if (rx_buffer != NULL) 
    {
        memset(rx_buffer, 0, UART_RCV_BUF_SIZE);
        total_received = 0;
        ESP_LOGD(TAG, "UART buffer cleared");
    } else {
        ESP_LOGW(TAG, "Cannot clear UART buffer: not initialized");
    }
} 