#ifndef __CIAS_CRC_H__
#define __CIAS_CRC_H__

#include <stdint.h>

/**
 * @brief Calculate CRC16-CCITT checksum
 * 
 * @param pre_crc Initial CRC value
 * @param data Data buffer
 * @param length Length of data
 * @return uint16_t CRC value
 */
uint16_t crc16_ccitt(uint16_t pre_crc, const uint8_t *data, uint32_t length);

#endif 