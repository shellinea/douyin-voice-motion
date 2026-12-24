/* Windows host replay. Run tests/stream.ps1 with Zig on PATH.
 * Mock HTTPS and UART, hash the actual pinned payload with Windows CNG.
 * Modes 0..9: normal, reconnect, corrupt first, ignored Range, bad length,
 * EOF, corrupt second, invalid next ID, already up to date, FINISH rejected.
 * The segment order 0..1,57..111,2..56,112..487 comes from the board trace.
 */
#include <windows.h>
#include <bcrypt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include <assert.h>
#define OTA_PACK_LENGTH 4096
#define OTA_INVALID_HEAD_LENGTH 32768
#include "d1306_packets.h"
#define HTTP_RETRY_COUNT 3
#define OTA_MAX_RETRIES 3
#define HTTP_READ_TIMEOUT_MS 15000
#define HTTP_BUFFER_SIZE 2048
#define MSG_TYPE_OTA_START 161
#define MSG_TYPE_OTA_DATA 162
#define ESP_OK 0
#define ESP_LOGE(...)
#define ESP_LOGI(...)
#define ESP_LOGW(...)
#define vTaskDelay(x)
#define esp_timer_get_time() 0
#define qmsd_malloc malloc
#define qmsd_free free
#define esp_crt_bundle_attach 1
#define cias_uart_clear_buffer()
#define enter_ota_mode() true
#define cias_ota_send_package() 0
typedef void* esp_http_client_handle_t;
typedef struct {const char*url;int timeout_ms,buffer_size,crt_bundle_attach;} esp_http_client_config_t;
static unsigned char image[D1306_IMAGE_SIZE];
static unsigned pkg_count,pos,opens,num,current,started,ended,mode,live;
static struct {int data;} ota_pack={1};
static BCRYPT_ALG_HANDLE alg;
int mbedtls_sha256(uint8_t*b,size_t n,uint8_t*d,int a){return BCryptHash(alg,NULL,0,b,n,d,32);}
void* esp_http_client_init(esp_http_client_config_t*c){assert(!live);live++;return image;}
void esp_http_client_cleanup(void*c){assert(live==1);live--;}
int esp_http_client_set_header(void*c,const char*k,const char*v){if(!strcmp(k,"Range"))assert(sscanf(v,"bytes=%u-",&pos)==1);return 0;}
int esp_http_client_open(void*c,int i){opens++;return 0;}
int esp_http_client_fetch_headers(void*c){return sizeof image-pos-(mode==4);}
int esp_http_client_get_status_code(void*c){return mode==3?200:206;}
int esp_http_client_read(void*c,char*b,int n){
 if(n>197)n=197;
 if((mode==1&&opens==1&&pos>32768+400)||mode==5)return 0;
 assert(pos+n<=sizeof image);
 memcpy(b,image+pos,n);
 if(mode==2|| (mode==6&&pos==32768+4096))b[0]^=1;
 pos+=n;return n;
}
void cias_uart_set_ota_flag(bool f){started++;}
bool cias_ota_data_start(uint32_t n,uint8_t*v){assert(n==1995795&&v[0]==2&&!v[1]&&v[2]==3);return true;}
void cias_ota_data_transport(uint8_t*b,uint16_t n,uint16_t id){
 current=id;num++;assert(n==(id==487?1043:4096));assert(!memcmp(image+32768+id*4096,b,n));
}
bool cias_ota_recv_ack(int t,int type,uint8_t*a){
 if(type==161)return true;
 unsigned next=current==1?57:current==111?2:current==56?112:current==487?489:current+1;
 if(mode==7)next=490;
 if(mode==8&&current==1)next=489;
 a[0]=1;a[1]=current>>8;a[2]=current;a[3]=next>>8;a[4]=next;return true;
}
#define OTA_RECV_TIMEOUT_MS 1000
bool cias_ota_finish(void){ended++;return mode!=9;}
#include "stream-under-test.inc"
int main(int argc,char**argv){
 assert(argc==3);
 FILE*f=fopen(argv[1],"rb");assert(f&&fread(image,1,sizeof image,f)==sizeof image);fclose(f);
 assert(!BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,NULL,0));
 for(mode=0;mode<10;mode++){
 opens=num=started=ended=0;
 bool ok=cias_ota_start_update_from_url("https://example.invalid");
 assert(ok==(mode<2||mode==8));assert(!live);
 if(mode<2)assert(num==488&&opens==4+mode&&ended==1);
 if(mode>=2&&mode<=5)assert(!started&&!num);
 if(mode==6||mode==7)assert(num==1&&!ended);
 if(mode==8)assert(num==2&&ended==1);
 if(mode==9)assert(ended==1);
 printf("case %u: %u packets, %u opens PASS\n",mode,num,opens);
 }
 // A cached 2.0.2 response has the same length but a different first packet.
 f=fopen(argv[2],"rb");assert(f&&fread(image,1,sizeof image,f)==sizeof image);fclose(f);
 mode=opens=num=started=ended=0;
 assert(!cias_ota_start_update_from_url("https://example.invalid"));
 assert(!live&&!started&&!num&&!ended);
 puts("cached 2.0.2 rejected before UART switch PASS");
 return 0;
}
