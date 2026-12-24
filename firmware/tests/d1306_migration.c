#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cias_ota_ver_check.h"

#undef assert
#define assert(x) do { if (!(x)) { fprintf(stderr,"failure line %d %s\n",__LINE__,#x); exit(1); } } while(0)
#define CI_ASSERT(x,msg) assert(x)
#define pvPortMalloc malloc
#define vPortFree free
#define mprintf(...) ((void)0)
#define FILECONFIG_SPIFLASH_START_ADDR 0x6000
#define USER_CODE_AREA_STA_OK 0xf0
#define USER_CODE_AREA_STA_OLD 0xc0
#define OTA_SEQUENTIAL_UPGRADE 0
#define pause_asr(...)
#define iwdg_close(...)
#define scu_set_device_reset(...)
#define flash_init(...)
#define scu_set_dma_mode(...)
#define vTaskSuspendAll()
#define xTimerStop(...)
typedef void *TimerHandle_t;
TimerHandle_t ota_request_timer;
#include "config.inc"
static partition_check_t partition_check;
static ota_status_t ota_status;
static unsigned char mem[4194304], target[4194304];
static int table_erases;
static void post_ota_erase_flash(uint32_t addr, uint32_t n) {
    assert(addr>=0x6000 && addr+n<=NV_DATA_OFFSET && !(addr%4096) && !(n%4096));
    memset(mem+addr,255,n);
    if(addr==0x6000) ++table_erases;
}
static void post_ota_write_flash(void *buf,uint32_t addr,uint32_t n) {
    assert(addr>=0x6000 && addr+n<=NV_DATA_OFFSET);
    for(unsigned i=0;i<n;i++) assert(mem[addr+i]==255);
    memcpy(mem+addr,buf,n);
}
static void post_ota_read_flash(void *buf,uint32_t addr,uint32_t n) {
    assert((uint64_t)addr+n<=sizeof mem);
    memcpy(buf,mem+addr,n);
}
static uint16_t crc16_ccitt(uint16_t v,const unsigned char *p,uint32_t n) {
    while(n--) {
        v ^= *p++ << 8;
        for(int j=0;j<8;j++) v=(v<<1)^((v&0x8000)?0x1021:0);
    }
    return v;
}
#include "sdk.inc"

static size_t load(const char *path,unsigned char *dst) {
    FILE *f=fopen(path,"rb"); assert(f);
    size_t n=fread(dst,1,sizeof mem,f); fclose(f); return n;
}
int main(int argc,char **argv) {
    setbuf(stdout,NULL);
    assert(argc==3 && sizeof(partition_table_t)==278);
    memset(mem,255,sizeof mem);
    load(argv[1],mem);
    size_t len=load(argv[2],target);
    partition_table_t *table=(void*)(mem+0x6000), original=*table;
    assert(check_ota_finish()==PARTITION_OK);
    if(original.soft_ware_version==0x20000) {
        partition_table_t probe=original;
        probe.asr_cmd_model_crc=42655;
        probe.dnn_model_crc=47521;
        probe.user_file_crc=43326;
        printf("reference with three observed CRCs: %u, COM4 reported 7677\n",
               get_partition_table_crc(&probe));
        assert(get_partition_table_crc(&probe)!=7677);
    }
    assert(original.nv_data_offset==NV_DATA_OFFSET && original.nv_data_size==NV_DATA_SIZE);
    uint16_t count=(len-32768+4095)/4096, id=0;
    unsigned sent=0;
    ota_start();
    while(id<count) {
        assert(++sent<=count);
        size_t pos=32768+4096*id, n=len-pos<4096?len-pos:4096;
        assert(pos<len && pos==ota_status.offset+ota_status.recv_size && ota_status.recv_size+n<=ota_status.partition_size);
        ota_write_flash_data(target+pos,n);
        uint16_t next=id+1;
        int rc=get_ota_partition_status(&next,count,4096);
        assert(rc>=0);
        if(rc==1 && next<count) {
            printf("after %u -> %u, erased [%u,%u), table_valid=%d all_crc_ok=%d\n",
                   id,next,ota_status.offset,ota_status.offset+ota_status.partition_size,
                   get_partition_table_crc(table)==table->patitiontablechecksum,
                   check_partition_crc(table));
            if(id==1 && original.soft_ware_version==0x20000) {
                assert(next==57);
                assert(check_ota_finish()==PARTITION_ERRO);
                puts("boot-time partition check at first data erase: PARTITION_ERRO");
                assert(get_partition_crc(original.user_code1_offset,original.user_code1_size)==original.user_code1_crc);
                assert(get_partition_crc(original.asr_cmd_model_offset,original.asr_cmd_model_size)!=original.asr_cmd_model_crc);
            }
        }
        id=next;
    }
    assert(id==count+1 && check_ota_finish()==PARTITION_OK);
    assert(d1306_is_doa_v203(table));
    assert(!memcmp(mem+40960,target+40960,len-40960));
    printf("PASS sent=%u table_erases=%d final_checksum=%u\n",sent,table_erases,table->patitiontablechecksum);
}
