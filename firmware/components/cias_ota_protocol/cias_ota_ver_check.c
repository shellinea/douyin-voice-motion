#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/ringbuf.h"
#include "freertos/task.h"
#include "esp_err.h"
#include "esp_log.h"
#include "qmsd_d1306_ota.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "storage_nvs.h"
#include "string.h"
#include <stdio.h>
#include "cias_ota_ver_check.h"
#include "cias_uart.h"
extern void set_d1306_ver_flag(bool flag);
#include "audio_hardware.h"

#define TAG "cias_ota_ver_check"

// 内存检查帮助函数
static bool check_memory_sufficient(size_t required_size, const char* operation)
{
    uint32_t free_heap = esp_get_free_heap_size();
    if (free_heap < required_size) {
        ESP_LOGW(TAG, "Insufficient memory for %s: %lu bytes free, %lu required", 
                operation, free_heap, (uint32_t)required_size);
        return false;
    }
    return true;
}

// After a failed transfer, query the running image once without scheduling
// another automatic reboot. A subsequent manual boot can try again.
#define D1306_DOA_RECHECK 3
static bool recheck_only;
bool d1306_ota_check(partition_table_t *partition_table) 
{
    if (partition_table == NULL) {
        ESP_LOGE(TAG, "Invalid partition table pointer");
        return false;
    }
    
#ifdef D1306_TABLE_ONLY
    _Static_assert(sizeof(partition_table_t)==278, "unexpected D1306 table size");
    const uint8_t *raw = (const uint8_t *)partition_table;
    for (unsigned i=0; i<sizeof(*partition_table); i+=32) {
        char line[65];
        unsigned n=0;
        while (n<32 && i+n<sizeof(*partition_table)) {
            snprintf(line+2*n,3,"%02x",raw[i+n]);
            ++n;
        }
        ESP_LOGW(TAG,"D1306_TABLE %u %s",i,line);
    }
    return false;
#endif
    ESP_LOGI(TAG, "manu_facturer_id: %" PRIu32, partition_table->manu_facturer_id);
    ESP_LOGI(TAG, "product_id: %" PRIu32 "%" PRIu32, partition_table->product_id[0], partition_table->product_id[1]);
    ESP_LOGI(TAG, "hard_ware_name = %s", (char *)partition_table->hard_ware_name);
    ESP_LOGI(TAG, "hard_ware_version = %lu", partition_table->hard_ware_version );
    ESP_LOGI(TAG, "soft_ware_name = %s", (char *)partition_table->soft_ware_name);
    ESP_LOGI(TAG, "soft_ware_version = %lu", partition_table->soft_ware_version );
    ESP_LOGI(TAG, "bootloader_version = %lu", partition_table->bootloader_version );
    ESP_LOGI(TAG, "ChipName = %s", partition_table->ChipName);
    ESP_LOGI(TAG, "FirmwareFormatVer = %u",   partition_table->FirmwareFormatVer);
    ESP_LOGI(TAG, "reserve = %s", partition_table->reserve );
    
    ESP_LOGI(TAG, "user_code1_offset = %lu", partition_table->user_code1_offset );
    ESP_LOGI(TAG, "user_code1_crc = %lu", partition_table->user_code1_crc );

    ESP_LOGI(TAG, "user_code2_offset = %lu", partition_table->user_code2_offset );
    ESP_LOGI(TAG, "user_code2_crc = %lu", partition_table->user_code2_crc );

    ESP_LOGI(TAG, "asr_cmd_model_offset = %lu",   partition_table->asr_cmd_model_offset);
    ESP_LOGI(TAG, "asr_cmd_model_crc = %lu",   partition_table->asr_cmd_model_crc);

    ESP_LOGI(TAG, "dnn_model_offset = %lu",   partition_table->dnn_model_offset);
    ESP_LOGI(TAG, "dnn_model_crc = %lu",   partition_table->dnn_model_crc);

    ESP_LOGI(TAG, "voice_offset = %lu",   partition_table->voice_offset);
    ESP_LOGI(TAG, "voice_crc = %lu",   partition_table->voice_crc);

    ESP_LOGI(TAG, "user_file_offset = %lu",   partition_table->user_file_offset);
    ESP_LOGI(TAG, "user_file_crc = %lu",   partition_table->user_file_crc);

    ESP_LOGI(TAG, "nv_data_offset = %lu",   partition_table->nv_data_offset);
    ESP_LOGI(TAG, "nv_data_size = %lu",   partition_table->nv_data_size);

    ESP_LOGI(TAG, "patitiontablechecksum = %u",   partition_table->patitiontablechecksum);
    
    if (d1306_is_doa_v203(partition_table)) {
        ESP_LOGI(TAG, "D1306 DOA 2.0.3 already installed");
        return false;
    }
    if (!d1306_can_migrate(partition_table)) {
        ESP_LOGW(TAG, "Incompatible D1306 layout, content or table integrity; skipping OTA");
        return false;
    }
    ESP_LOGI(TAG, "D1306 source layout compatible (%s), target 2.0.3, query_only=%u",
             partition_table->user_code2_offset == 262144 ? "V100" : "2.0.2",
             (unsigned)recheck_only);
    return !recheck_only && FIRMWARE_URL[0];
}
// ota结束音频播放标志
bool ota_completed_ing = false;

void check_version_mismatch_flag(void) 
{
    esp_err_t err = ESP_OK;
    uint8_t version_mismatch = 0;
    uint8_t ota_completed = 0;
    ESP_LOGI(TAG, "check_version_mismatch_flag");
    
    // 记录初始内存状态
    uint32_t initial_free_heap = esp_get_free_heap_size();
    ESP_LOGI(TAG, "Initial free heap: %lu bytes", initial_free_heap);

    // An unconfigured test build must never download the previous release.
    if (FIRMWARE_URL[0] == '\0') {
        ESP_LOGE(TAG, "D1306 OTA URL not configured; automatic update disabled");
        cias_uart_set_ota_flag(false);
        set_d1306_ver_flag(true);
        return;
    }

    // 检查OTA完成标志
    err = storage_nvs_read_u8("ota_completed", &ota_completed);
    if (err == ESP_OK) 
    {
        if(ota_completed == 1)
        {
            ESP_LOGI(TAG, "System booted after OTA completion");
            
            // 检查是否有足够内存播放音频
            if (check_memory_sufficient(30000, "play OTA completion audio")) {
                // 播放OTA完成音频
                audio_hardware_write_ota_completed();
                ota_completed_ing = true;
                vTaskDelay(pdMS_TO_TICKS(20));
            } else {
                ESP_LOGW(TAG, "Skipping OTA completion audio due to low memory");
            }

            // 清除OTA完成标志
            err = storage_nvs_write_u8("ota_completed", 0);
            if (err == ESP_OK) 
            {
                ESP_LOGI(TAG, "OTA completion flag cleared");
            } else {
                ESP_LOGE(TAG, "Failed to clear OTA completion flag: %s", esp_err_to_name(err));
            }
        }else{
            ESP_LOGI(TAG, "------ System start ------");
        }
    }
    else
    {
        ESP_LOGE(TAG, "Error reading OTA completion flag: %s", esp_err_to_name(err));
    }

    // 检查版本不匹配标志
    err = storage_nvs_read_u8("ver_mismatch", &version_mismatch);
    if (err == ESP_OK) 
    {
        if (version_mismatch == D1306_DOA_RECHECK) {
            recheck_only = true;
            ESP_LOGW(TAG, "D1306 OTA recovery: query only for this boot");
            storage_nvs_write_u8("ver_mismatch", 0);
        }
        if (version_mismatch == D1306_DOA_PENDING)
        {
            ESP_LOGI(TAG, "Version mismatch detected from previous boot");
            
            // 检查是否有足够内存执行OTA
            if (!check_memory_sufficient(40000, "OTA update")) {
                set_d1306_ver_flag(true);
                ESP_LOGW(TAG, "Insufficient memory for OTA update, will try again later");
                return;
            }
            
            // 使用FIRMWARE_URL宏
            ESP_LOGI(TAG, "Using firmware URL: %s", FIRMWARE_URL);
            // 设置OTA标志
            // Switch UART only after verifying the first HTTPS packet.
            cias_uart_set_ota_flag(false);
            
            // 清空UART缓冲区，确保没有干扰数据
            cias_uart_clear_buffer();

            // 添加重试逻辑
            // Arm recovery before transfer so even an unexpected reset is bounded.
            if (storage_nvs_write_u8("ver_mismatch", D1306_DOA_RECHECK) != ESP_OK) {
                ESP_LOGE(TAG, "Cannot persist OTA recovery flag; deferring update");
                set_d1306_ver_flag(true);
                return;
            }
            bool ota_success = false;
            int retry_count = 0;
            const int max_retries = 3;  // 最多重试3次
            while (!ota_success && retry_count < max_retries) {
                // 初始化OTA
                if (qmsd_d1306_ota_init()) 
                {
                    ESP_LOGI(TAG, "OTA initialized successfully");
                    // 记录开始OTA前的内存状态
                    ESP_LOGI(TAG, "Pre-OTA free heap: %lu bytes", esp_get_free_heap_size());
                    
                    // 使用FIRMWARE_URL进行OTA更新
                    ESP_LOGI(TAG, "Starting OTA update (attempt %d/%d)", retry_count+1, max_retries);
                    
                    if (qmsd_d1306_ota_update_firmware_from_url(FIRMWARE_URL)) 
                    {
                        ESP_LOGI(TAG, "OTA update successful");
                        ota_success = true;
                    } else {
                        // 在重试前清理资源
                        cias_uart_clear_buffer();
                    }
                    
                    // 释放资源
                    qmsd_d1306_ota_deinit();
                    
                    // 只有在OTA成功时才设置标志
                    if (ota_success) {
                        // 设置OTA完成标志
                        err = storage_nvs_write_u8("ota_completed", 1);
                        if (err == ESP_OK) {
                            ESP_LOGI(TAG, "OTA completion flag set");
                        } else {
                            ESP_LOGE(TAG, "Failed to set OTA completion flag: %s", esp_err_to_name(err));
                        }

                        // 清除版本不匹配标志
                        err = storage_nvs_write_u8("ver_mismatch", 0);
                        if (err == ESP_OK) {
                            ESP_LOGI(TAG, "Version mismatch flag cleared");
                        } else {
                            ESP_LOGE(TAG, "Failed to clear version mismatch flag: %s", esp_err_to_name(err));
                        }
                        
                        // 等待数据写入完成
                        vTaskDelay(pdMS_TO_TICKS(200));
                        
                        // 复位
                        ESP_LOGI(TAG, "Restarting system...");
                        extern void set_restart_need_press(int need_press);
                        set_restart_need_press(0xaa55a55a);
                        esp_restart();
                    } 
                    else 
                    {
                        // ESP_LOGE(TAG, "OTA update failed after %d attempts", max_retries);
                        ESP_LOGE(TAG, "OTA update failed on attempt %d", retry_count+1);
                        retry_count++;
                        // 只有在不是最后一次重试时才延时
                        if (retry_count < max_retries) {
                            ESP_LOGI(TAG, "Waiting before retry...");
                            vTaskDelay(pdMS_TO_TICKS(3000)); // 延时3秒再重试
                        }
                    }
                } else {
                    ESP_LOGE(TAG, "Failed to initialize OTA");
                    ++retry_count;
                }
            }
            if(retry_count >= max_retries)
            {
                ESP_LOGE(TAG, "D1306 OTA retries exhausted");
                if (!cias_uart_get_ota_flag()) {
                    // No transfer started. Normal boot can continue.
                    storage_nvs_write_u8("ver_mismatch", 0);
                    set_d1306_ver_flag(true);
                    return;
                }
                // 复位
                ESP_LOGI(TAG, "Restarting system...");
                extern void set_restart_need_press(int need_press);
                set_restart_need_press(0xaa55a55a);
                esp_restart();
            }
        }
        else
        {
            ESP_LOGW(TAG, "DO NOT OTA");
            // 设置OTA标志
            cias_uart_set_ota_flag(false);
            
            // 检查是否有足够内存获取系统版本
            if (check_memory_sufficient(5000, "get system version")) {
                // 获取从机系统版本
                extern void audio_hardware_write_get_sys_version(void);
                audio_hardware_write_get_sys_version();
            }
        }
    }
    else
    {
        ESP_LOGE(TAG, "Error reading version mismatch flag: %s", esp_err_to_name(err));
        // 设置OTA标志
        cias_uart_set_ota_flag(false);
        
        // 检查是否有足够内存获取系统版本
        if (check_memory_sufficient(5000, "get system version")) {
            // 获取从机系统版本
            extern void audio_hardware_write_get_sys_version(void);
            audio_hardware_write_get_sys_version();
        }
    }

    
    
    // 记录最终内存状态
    ESP_LOGI(TAG, "Final free heap: %lu bytes (used: %lu bytes)", 
             esp_get_free_heap_size(), 
             initial_free_heap - esp_get_free_heap_size());
}
