#ifndef __CIAS_OTA_VER_CHECK_H__
#define __CIAS_OTA_VER_CHECK_H__

#include <stdint.h>
#include <stdbool.h>
#pragma pack(1)
typedef struct
{
    uint32_t manu_facturer_id;    //32Bit
    uint32_t product_id[2];      //64Bit (MAC Address)
//    
    uint32_t hard_ware_name[16];        //String
    uint32_t hard_ware_version;         //Vm.n.x.y
    uint32_t soft_ware_name[16];        //String,Exporting to Packet file name
    uint32_t soft_ware_version;         //Vm.n.x.y
//    
    uint32_t bootloader_version; //Vm.n.x.y
    char ChipName[9];
    uint8_t FirmwareFormatVer;
    uint8_t reserve[4];
//    
    uint32_t user_code1_version;
    uint32_t user_code1_offset;
    uint32_t user_code1_size;
    uint32_t user_code1_crc;
    uint8_t user_code1_status;
//    
    uint32_t user_code2_version;
    uint32_t user_code2_offset;
    uint32_t user_code2_size;
    uint32_t user_code2_crc;
    uint8_t user_code2_status;
//    
    uint32_t asr_cmd_model_version;
    uint32_t asr_cmd_model_offset;
    uint32_t asr_cmd_model_size;
    uint32_t asr_cmd_model_crc;
    uint8_t asr_cmd_model_status;
//    
    uint32_t dnn_model_version;
    uint32_t dnn_model_offset;
    uint32_t dnn_model_size;
    uint32_t dnn_model_crc;
    uint8_t dnn_model_status;
//    
    uint32_t voice_version;
    uint32_t voice_offset;
    uint32_t voice_size;
    uint32_t voice_crc;
    uint8_t voice_status;
//
    uint32_t user_file_version;
    uint32_t user_file_offset;
    uint32_t user_file_size;
    uint32_t user_file_crc;
    uint8_t user_file_status;
//
    uint32_t nv_data_offset;
    uint32_t nv_data_size;

    uint16_t patitiontablechecksum;
    //uint32_t partition_table_crc32;
}partition_table_t; 
#pragma pack()

// 远程固件版本 --- 当前客户版本
// #define USER_CODE1_OFFSET 40960
// #define USER_CODE1_CRC 28380
// #define USER_CODE2_OFFSET 262144
// #define USER_CODE2_CRC 28380
// #define ASR_CMD_MODEL_OFFSET 483328
// #define ASR_CMD_MODEL_CRC 56406
// #define DNN_MODEL_OFFSET 491520
// #define DNN_MODEL_CRC 254
// #define VOICE_OFFSET 1712128
// #define VOICE_CRC 37862
// #define USER_FILE_OFFSET 2019328
// #define USER_FILE_CRC 12600
// #define NV_DATA_OFFSET 4177920
// #define NV_DATA_SIZE 16384
// #define PARTITION_TABLE_CHECKSUM 7411
#define FIRMWARE_URL ""

#define USER_CODE1_OFFSET 40960
#define USER_CODE1_CRC 32250
#define USER_CODE2_OFFSET 262144
#define USER_CODE2_CRC 32250
#define ASR_CMD_MODEL_OFFSET 483328
#define ASR_CMD_MODEL_CRC 56406
#define DNN_MODEL_OFFSET 491520
#define DNN_MODEL_CRC 254
#define VOICE_OFFSET 1712128   
#define VOICE_CRC 37862
#define USER_FILE_OFFSET 2019328
#define USER_FILE_CRC 12600   
#define NV_DATA_OFFSET 4177920
#define NV_DATA_SIZE 16384
#define PARTITION_TABLE_CHECKSUM 7569

#define FIRMWARE_URL ""

bool d1306_ota_check(partition_table_t *partition_table);
void check_version_mismatch_flag(void);

#endif