#ifndef __CIAS_OTA_VER_CHECK_H__
#define __CIAS_OTA_VER_CHECK_H__

#include <stdint.h>
#include <stddef.h>
#include <string.h>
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
// #define FIRMWARE_URL        ""

#define USER_CODE1_OFFSET 40960
#define USER_CODE1_CRC 19531
#define USER_CODE2_OFFSET 266240
#define USER_CODE2_CRC 19531
#define ASR_CMD_MODEL_OFFSET 491520
#define ASR_CMD_MODEL_CRC 56406
#define DNN_MODEL_OFFSET 499712
#define DNN_MODEL_CRC 254
#define VOICE_OFFSET 1720320
#define VOICE_CRC 37862
#define USER_FILE_OFFSET 2027520
#define USER_FILE_CRC 12600
#define NV_DATA_OFFSET 4177920
#define NV_DATA_SIZE 16384
#define PARTITION_TABLE_CHECKSUM 7436

#define FIRMWARE_URL ""

static inline bool d1306_doa_layout(const partition_table_t *p, uint32_t crc, uint32_t size)
{
    return p && p->user_code1_offset == USER_CODE1_OFFSET && p->user_code1_crc == crc &&
           p->user_code2_offset == USER_CODE2_OFFSET && p->user_code2_crc == crc &&
           p->user_code1_size == size && p->user_code2_size == size &&
           p->asr_cmd_model_offset == ASR_CMD_MODEL_OFFSET && p->asr_cmd_model_crc == ASR_CMD_MODEL_CRC &&
           p->dnn_model_offset == DNN_MODEL_OFFSET && p->dnn_model_crc == DNN_MODEL_CRC &&
           p->voice_offset == VOICE_OFFSET && p->voice_crc == VOICE_CRC &&
           p->user_file_offset == USER_FILE_OFFSET && p->user_file_crc == USER_FILE_CRC &&
           p->nv_data_offset == NV_DATA_OFFSET && p->nv_data_size == NV_DATA_SIZE;
}

static inline bool d1306_is_doa_v203(const partition_table_t *p)
{
    return d1306_doa_layout(p, USER_CODE1_CRC, 221376) &&
           p->soft_ware_version == 0x00020003u &&
           p->patitiontablechecksum == PARTITION_TABLE_CHECKSUM;
}

static inline bool d1306_is_doa_v202(const partition_table_t *p)
{
    return d1306_doa_layout(p, 35350, 221248) &&
           p->soft_ware_version == 0x00020002u && p->patitiontablechecksum == 7195;
}

// Check the received table independently of any particular release number.
// The SDK normalizes status bytes for the checksum. Require the settled
// dual-code format here so an interrupted migration is never a new source.
static inline bool d1306_source_table_valid(const partition_table_t *p)
{
    if (!p || p->FirmwareFormatVer != 1 || memcmp(p->ChipName, "CI130*", 6) ||
        p->user_code1_status != 0xf0 || p->user_code2_status != 0xf0 ||
        p->asr_cmd_model_status || p->dnn_model_status || p->voice_status ||
        p->user_file_status) return false;
    uint16_t sum = 0;
    const uint8_t *bytes = (const uint8_t *)p;
    for (size_t i=0; i<offsetof(partition_table_t, patitiontablechecksum); ++i)
        sum += bytes[i];
    return sum == p->patitiontablechecksum;
}

// Force older pending flags (1, 2, 4) through a fresh query. 3 is recovery.
#define D1306_DOA_PENDING 5
static inline bool d1306_can_migrate(const partition_table_t *p)
{
    if (!d1306_source_table_valid(p) ||
        p->nv_data_offset != NV_DATA_OFFSET || p->nv_data_size != NV_DATA_SIZE ||
        p->asr_cmd_model_size != 6103 || p->dnn_model_size != 1218472 ||
        p->voice_size != 304914 || p->user_file_size != 1043) return false;
    if (d1306_doa_layout(p, 35350, 221248)) return true;
    return p->user_code1_size == 221040 && p->user_code2_size == 221040 &&
           p->user_code1_offset == 40960 && p->user_code1_crc == 32250 &&
           p->user_code2_offset == 262144 && p->user_code2_crc == 32250 &&
           p->asr_cmd_model_offset == 483328 && p->asr_cmd_model_crc == ASR_CMD_MODEL_CRC &&
           p->dnn_model_offset == 491520 && p->dnn_model_crc == DNN_MODEL_CRC &&
           p->voice_offset == 1712128 && p->voice_crc == VOICE_CRC &&
           p->user_file_offset == 2019328 && p->user_file_crc == USER_FILE_CRC;
}

bool d1306_ota_check(partition_table_t *partition_table);
void check_version_mismatch_flag(void);

#endif