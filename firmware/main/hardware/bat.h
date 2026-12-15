#pragma once

/**
 * @brief Initialize the battery monitoring system.
 * 
 * @param adc_pin ADC pin number for battery voltage measurement.
 * @param charge_full_pin GPIO pin number for charge full detection.
 */
void bat_init(int adc_pin, int charge_full_pin);

/**
 * @brief Get the current battery percentage.
 * 
 * @return uint8_t Battery percentage (0-100).
 */
uint8_t bat_get_percent();

/**
 * @brief Check if USB power is valid.
 * 
 * @return uint8_t 1 if USB power is valid, 0 otherwise.
 */
uint8_t bat_get_usb_valid();

/**
 * @brief Get the current battery voltage in millivolts.
 * 
 * @return uint32_t Battery voltage in millivolts.
 */
uint32_t bat_get_volt_mv();

/**
 * @brief Check if the battery is currently charging.
 * 
 * @return uint8_t 1 if the battery is charging, 0 otherwise.
 */
uint8_t bat_in_charge();
