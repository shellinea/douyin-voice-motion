#include <stdio.h>
#include "driver/adc.h"
#include "string.h"
#include "esp_adc_cal.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_continuous.h"

#include "qmsd_utils.h"

#define TAG "BATTERY"

#define ADC_READ_LENGTH 20 * SOC_ADC_DIGI_RESULT_BYTES
#define BAT_DIV_COEFF 4.0
#define BAT_ADC_ATTEN_DB ADC_ATTEN_DB_2_5
#define BAT_ADC_VOLT_COMPENSATION 20  // 补偿电压，在ADC_ATTEN_DB_2_5的时候，不知道为什么会有20mv的电压偏差

static adc_cali_handle_t adc1_cali_chan0_handle = NULL;
static adc_channel_t g_bat_adc_channel = 0;
static adc_continuous_handle_t adc_cont_handle = NULL;
static uint32_t g_bat_voltage = 0;
static uint8_t g_bat_charge_full = 0;
static uint8_t g_bat_percent = 0;
static uint8_t g_usb_valid = 0;       // 指示是否有USB插入进行供电
static int g_charge_full_pin = -1;

/**
 * @brief Initialize the ADC calibration.
 * 
 * @param unit ADC unit.
 * @param channel ADC channel.
 * @param atten ADC attenuation.
 * @param out_handle Output handle for the calibration.
 * @return true if calibration is successful, false otherwise.
 */
static bool adc_calibration_init(adc_unit_t unit, adc_channel_t channel, adc_atten_t atten, adc_cali_handle_t* out_handle) {
    adc_cali_handle_t handle = NULL;
    esp_err_t ret = ESP_FAIL;
    bool calibrated = false;

    // Create calibration scheme
    ESP_LOGI(TAG, "calibration scheme version is %s", "Curve Fitting");
    adc_cali_curve_fitting_config_t cali_config = {
        .unit_id = unit,
        .chan = channel,
        .atten = atten,
        .bitwidth = ADC_BITWIDTH_12,
    };
    ret = adc_cali_create_scheme_curve_fitting(&cali_config, &handle);
    if (ret == ESP_OK) {
        calibrated = true;
    }

    *out_handle = handle;  // Output the calibration handle
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Calibration Success");
    } else if (ret == ESP_ERR_NOT_SUPPORTED || !calibrated) {
        ESP_LOGW(TAG, "eFuse not burnt, skip software calibration");
    } else {
        ESP_LOGE(TAG, "Invalid arg or no memory");
    }

    return calibrated;
}

/**
 * @brief Calculate the battery percentage based on the voltage.
 * 
 * @param volt_mv Battery voltage in millivolts.
 * @return uint8_t Battery percentage (0-100).
 */
static uint8_t bat_volt_calculate_percent(uint32_t volt_mv) {
    double y;
    double x = (double)volt_mv / 1000.0;
    if (x < 3.45) {
        y = 0;
    } else if (x >= 3.4 && x <= 3.59) {
        y = 0.0882 * x * x - 0.4418 * x + 0.5476;
    } else if (x > 3.59 && x <= 4.049) {
        y = -5.5508 * x * x * x + 64.741 * x * x - 249.57 * x + 318.5;
    } else if (x > 4.049 && x <= 4.2) {
        y = -2.8846 * x * x + 24.51 * x - 51.049;
    } else {
        y = 1;
    }

    if (y < 0) {
        y = 0;
    };
    // 将y值映射到0到100的范围
    uint8_t y_mapped = y * 100;
    if (y_mapped > 100) {
        y_mapped = 100;
    }
    return y_mapped;
}

/**
 * @brief Read the battery voltage once.
 * 
 * @return uint32_t Battery voltage in millivolts.
 */
static uint32_t bat_adc_volt_read_single() {
    uint8_t result[ADC_READ_LENGTH];
    uint32_t ret_num = 0;

    adc_continuous_flush_pool(adc_cont_handle);
    adc_continuous_start(adc_cont_handle);
    adc_continuous_read(adc_cont_handle, result, ADC_READ_LENGTH, &ret_num, 1000);
    adc_continuous_stop(adc_cont_handle);

    uint32_t value_total = 0;
    int voltage = 0;
    for (int i = 0; i < ret_num; i += SOC_ADC_DIGI_RESULT_BYTES) {
        adc_digi_output_data_t* p = (adc_digi_output_data_t*)&result[i];
        uint32_t data = p->type2.data;
        value_total += data;
    }
    value_total = value_total / (ret_num / SOC_ADC_DIGI_RESULT_BYTES);
    adc_cali_raw_to_voltage(adc1_cali_chan0_handle, value_total, &voltage);
    voltage = BAT_DIV_COEFF * (voltage + BAT_ADC_VOLT_COMPENSATION);
    return voltage;
}

/**
 * @brief Compare two uint32_t values.
 * 
 * @param a Pointer to the first value.
 * @param b Pointer to the second value.
 * @return int Comparison result.
 */
static int compare_uint32(const void* a, const void* b) {
    // 强制转换为 uint32_t 指针后比较
    uint32_t val_a = *(uint32_t*)a;
    uint32_t val_b = *(uint32_t*)b;

    if (val_a < val_b) {
        return -1;
    } else if (val_a > val_b) {
        return 1;
    } else {
        return 0;
    }
}

/**
 * @brief Calculate the average voltage from a list of voltages.
 * 
 * @param volt_list List of voltages.
 * @param num Number of voltages.
 * @return uint32_t Average voltage.
 */
static uint32_t bat_take_average(uint32_t* volt_list, uint32_t num) {
    uint32_t volt_new[num];
    memcpy(volt_new, volt_list, num * sizeof(uint32_t));
    qsort(volt_new, num, sizeof(uint32_t), compare_uint32);
    uint32_t volt_total = 0;
    for (uint32_t i = 3; i < num - 3; i++) {
        volt_total += volt_new[i];
    }
    return volt_total / (num - 6);
}

/**
 * @brief 电池状态更新任务
 * 
 * 主要功能：
 * 1. 定期读取电池电压
 * 2. 检测USB插入/拔出状态
 * 3. 计算电池电量百分比
 * 4. 处理充电状态
 * 
 * @param param 任务参数（未使用）
 */
static void bat_update_task(void* param) {
    // 定义采样数组大小和变量
    uint8_t bat_average_num = 12;  // 采样数组大小
    uint32_t bat_average[bat_average_num];  // 存储电压采样值的数组
    uint8_t bat_ave_pos = 0;  // 当前采样位置
    uint32_t volt_min = 0xffffff;  // 记录最小电压值
    
    // 电量百分比稳定处理变量
    uint32_t last_bat_voltage = 0;  // 上次的电压值
    uint8_t bat_percent_cur = 0;    // 当前电量百分比
    uint16_t voltage_stable_cnt = 0; // 电压稳定计数器
    const uint16_t STABLE_COUNT_THRESHOLD = 3; // 稳定计数阈值

    // 初始化采样数组，避免开机时一阶滤波的迟滞效应
    for (uint8_t i = 0; i < bat_average_num; i++) {
        uint32_t voltage = bat_adc_volt_read_single();
        if (voltage > 0) {  // 添加有效性检查
            bat_average[i] = voltage;
        } else {
            bat_average[i] = 3700;  // 默认电压值
            ESP_LOGW(TAG, "Invalid voltage reading during init, using default");
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    while (1) {
        // 读取当前电压值
        uint32_t voltage = bat_adc_volt_read_single();
        
        // 添加电压有效性检查
        if (voltage == 0 || voltage > 5000) {  // 异常电压值
            ESP_LOGW(TAG, "Invalid voltage reading: %" PRIu32, voltage);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        
        // 检测USB拔出事件：当前电压小于4.4V且之前是USB供电状态
        uint8_t usb_unplug = (voltage < 4400) && (g_usb_valid == 1);
        // 更新USB供电状态：电压大于4.4V表示USB已插入
        g_usb_valid = voltage >= 4400;

        // USB供电状态处理
        if (g_usb_valid) {
            // 检查充电是否完成
            if (g_charge_full_pin > -1 && gpio_get_level(g_charge_full_pin) == 1) {
                g_bat_charge_full = 1;
            }
            // USB供电时，设置满电状态
            g_bat_voltage = 4400;
            g_bat_percent = 100;
            // 重置稳定计数器
            voltage_stable_cnt = 0;
            last_bat_voltage = 0;
            // ESP_LOGI(TAG, "USB供电");
            // ESP_LOGI(TAG, "g_bat_charge_full(1:充电完成 0:充电中): %" PRIu32, g_bat_charge_full);
            // ESP_LOGI(TAG, "g_usb_valid(1:usb插入 0:usb拔出): %d", g_usb_valid);
            // ESP_LOGI(TAG, "ADC: %" PRIu32 "mV, Filtered: %" PRIu32 "mV, Battery: %d%%", 
            //      voltage, g_bat_voltage, g_bat_percent);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        // 非USB供电状态处理
        g_bat_charge_full = 0;  // 清除充电完成标志
        
        // USB拔出时，重新初始化采样数组
        if (usb_unplug) {
            vTaskDelay(pdMS_TO_TICKS(200));  // 等待电压稳定
            for (uint8_t i = 0; i < bat_average_num; i++) {
                uint32_t init_voltage = bat_adc_volt_read_single();
                if (init_voltage > 0 && init_voltage < 5000) {
                    bat_average[i] = init_voltage;
                } else {
                    bat_average[i] = 3700;  // 使用默认值
                }
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            bat_ave_pos = 0;  // 重置采样位置
            volt_min = 0xffffff;  // 重置最小电压值
            voltage_stable_cnt = 0;  // 重置稳定计数器
            last_bat_voltage = 0;
        }

        // 更新采样数组
        bat_average[bat_ave_pos] = voltage;
        bat_ave_pos = (bat_ave_pos == (bat_average_num - 1)) ? 0 : bat_ave_pos + 1;
        
        // 计算平均电压值（去除最大和最小的3个值）
        uint32_t bat_ave = bat_take_average(bat_average, bat_average_num);
        
        // 更新最小电压值（用于防止电压跳变）
        if (volt_min > bat_ave) {
            volt_min = bat_ave;
        }

        // 使用最小电压值作为当前电池电压
        g_bat_voltage = volt_min;

        // 计算电池电量百分比
        bat_percent_cur = bat_volt_calculate_percent(g_bat_voltage);

        // 改进的电量百分比稳定处理 - 解决电量下降时无法更新的问题
        static uint32_t last_update_time = 0;  // 上次更新时间
        uint32_t current_time = xTaskGetTickCount();
        
        // 计算电量百分比变化幅度
        int percent_diff = abs((int)bat_percent_cur - (int)g_bat_percent);
        
        // 更新条件：
        // 1. 电压连续相同且达到稳定次数
        // 2. 或者电量变化超过2%（显著变化）
        // 3. 或者超过30秒未更新（强制更新）
        bool should_update = false;
        
        if (last_bat_voltage == g_bat_voltage) {
            // 电压连续相同，增加稳定计数
            voltage_stable_cnt++;
            if (voltage_stable_cnt >= STABLE_COUNT_THRESHOLD) {
                should_update = true;
                voltage_stable_cnt = 0;  // 重置计数器
            }
        } else {
            // 电压发生变化
            voltage_stable_cnt = 0;
            last_bat_voltage = g_bat_voltage;
            
            // 检查是否需要立即更新
            if (percent_diff >= 2) {  // 电量变化超过2%
                should_update = true;
                ESP_LOGI(TAG, "Battery percent changed significantly: %d%% -> %d%%", 
                         g_bat_percent, bat_percent_cur);
            }
        }
        
        // 强制更新检查（防止长时间不更新）
        if (last_update_time == 0) {
            last_update_time = current_time;  // 首次初始化
        } else if (pdTICKS_TO_MS(current_time - last_update_time) > 30000) {  // 超过30秒
            should_update = true;
            ESP_LOGI(TAG, "Force update battery percent after 30s timeout");
        }
        
        // 执行更新
        if (should_update) {
            // 添加电量变化幅度限制，防止单次跳变过大
            // 初始化标志，第一次更新时直接设置，避免启动时的限制
            static bool bat_percent_initialized = false;
            
            if (!bat_percent_initialized) {
                // 第一次初始化，直接设置电量值
                g_bat_percent = bat_percent_cur;
                bat_percent_initialized = true;
                ESP_LOGI(TAG, "Battery percent initialized: %d%%", g_bat_percent);
                ESP_LOGW(TAG, "ADC: %" PRIu32 "mV, Filtered: %" PRIu32 "mV, Battery: %d%%, Stable_cnt: %d", 
                        voltage, g_bat_voltage, g_bat_percent, voltage_stable_cnt);
            } else {
                // 后续更新，应用变化幅度限制
                int max_change_per_update = 5;  // 单次最大变化5%
                
                if (abs((int)bat_percent_cur - (int)g_bat_percent) > max_change_per_update) {
                    // 变化过大，进行渐进更新
                    if (bat_percent_cur > g_bat_percent) {
                        // 电量上升（通常不应该发生，除非从低电压恢复）
                        g_bat_percent += max_change_per_update;
                        if (g_bat_percent > bat_percent_cur) {
                            g_bat_percent = bat_percent_cur;
                        }
                    } else {
                        // 电量下降
                        g_bat_percent -= max_change_per_update;
                        if (g_bat_percent < bat_percent_cur) {
                            g_bat_percent = bat_percent_cur;
                        }
                    }
                    ESP_LOGI(TAG, "Battery percent gradual update: %d%% (target: %d%%)", 
                             g_bat_percent, bat_percent_cur);
                } else {
                    // 变化在合理范围内，直接更新
                    g_bat_percent = bat_percent_cur;
                    ESP_LOGW(TAG, "ADC: %" PRIu32 "mV, Filtered: %" PRIu32 "mV, Battery: %d%%, g_bat_charge_full(充电完成标志): %d", 
                            voltage, g_bat_voltage, g_bat_percent, g_bat_charge_full);
                }
            }
            last_update_time = current_time;
        }

        // // 记录调试信息
        // ESP_LOGW(TAG, "ADC: %" PRIu32 "mV, Filtered: %" PRIu32 "mV, Battery: %d%%, Stable_cnt: %d g_bat_charge_full(充电完成标志): %d", 
        //          voltage, g_bat_voltage, g_bat_percent, voltage_stable_cnt, g_bat_charge_full);
        
        // 任务延时1秒
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/**
 * @brief Initialize the battery monitoring system.
 * 
 * @param adc_pin ADC pin number for battery voltage measurement.
 * @param charge_full_pin GPIO pin number for charge full detection.
 */
void bat_init(int adc_pin, int charge_full_pin) {
    if (charge_full_pin > -1) {
        gpio_config(&((gpio_config_t){
            .pin_bit_mask = 1ULL << charge_full_pin,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        }));
        g_charge_full_pin = charge_full_pin;
    }

    g_bat_adc_channel = adc_pin - 1;

    adc_continuous_handle_cfg_t adc_config = {
        .max_store_buf_size = 1024,
        .conv_frame_size = ADC_READ_LENGTH,
    };
    ESP_ERROR_CHECK(adc_continuous_new_handle(&adc_config, &adc_cont_handle));
    adc_continuous_config_t dig_cfg = {
        .sample_freq_hz = 1 * 1000,
        .conv_mode = ADC_CONV_SINGLE_UNIT_1,
        .format = ADC_DIGI_OUTPUT_FORMAT_TYPE2,
    };
    adc_digi_pattern_config_t adc_pattern = {
        .atten = BAT_ADC_ATTEN_DB,
        .channel = g_bat_adc_channel,
        .unit = ADC_UNIT_1,
        .bit_width = ADC_BITWIDTH_12,
    };
    dig_cfg.pattern_num = 1;
    dig_cfg.adc_pattern = &adc_pattern;
    ESP_ERROR_CHECK(adc_continuous_config(adc_cont_handle, &dig_cfg));

    adc_calibration_init(ADC_UNIT_1, g_bat_adc_channel, BAT_ADC_ATTEN_DB, &adc1_cali_chan0_handle);
    qmsd_thread_create(bat_update_task, "bat", 4 * 1024, NULL, 6, NULL, 1, 1);
}

/**
 * @brief Get the current battery percentage.
 * 
 * @return uint8_t Battery percentage (0-100).
 */
uint8_t bat_get_percent() {
    return g_bat_percent;
}

/**
 * @brief Check if USB power is valid.
 * 
 * @return uint8_t 1 if USB power is valid, 0 otherwise.
 */
uint8_t bat_get_usb_valid() {
    return g_usb_valid;
}

/**
 * @brief Get the current battery voltage in millivolts.
 * 
 * @return uint32_t Battery voltage in millivolts.
 */
uint32_t bat_get_volt_mv() {
    return g_bat_voltage;
}

/**
 * @brief Check if the battery is currently charging.
 * 
 * @return uint8_t 1 if the battery is charging, 0 otherwise.
 */
uint8_t bat_in_charge() {
    // g_bat_charge_full 充电完成标志 1 充电完成 0 充电中
    // g_usb_valid 充电标志 1 usb插入 0 usb拔出
    if (g_bat_charge_full || g_usb_valid == 0) {
        return 0;
    }
    return 1;
}
