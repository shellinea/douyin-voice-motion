/* Portable checks for the same policy and version classifier used on S3. */
#include <assert.h>
#include <stdio.h>
#include "doa_focus.h"
#include "cias_ota_ver_check.h"
int main(int argc, char **argv) {
    assert(argc == 2);
    for (int i=0; i<256; ++i) {
        uint8_t p[4] = {(uint8_t)i,0,0,0};
        int a = i <= 180 ? i : -1;
        assert(doa_decode(p,1)==a && doa_decode(p,4)==a);
        assert(doa_decode(p,0)==-1 && doa_decode(p,2)==-1 && doa_decode(p,3)==-1);
        p[1]=1;
        assert(doa_decode(p,4)==-1);
    }
    int expected[]={2100,1800,1500,1050,700};
    int lo[]={0,46,90,106,136}, hi[]={45,89,105,135,180};
    for(int i=0;i<5;i++)
        for(int a=lo[i];a<=hi[i];a++) assert(doa_pulse_us(a)==expected[i]);
    assert(!doa_pulse_us(-1) && !doa_pulse_us(181));
    assert(DOA_MOVE_MS==180 && DOA_HOLD_MS==2000);
    uint32_t start=UINT32_MAX-150;
    for(uint32_t t=0;t<3000;t++) {
        assert(doa_blocks(EYE_DOA,EYE_DOA,true,start+t,start,2180)==(t<2180));
        assert(doa_blocks(EYE_AMBIENT,EYE_DOA,true,start+t,start,2180)==(t<2180));
        assert(!doa_blocks(EYE_EXPLICIT,EYE_DOA,true,start+t,start,2180));
    }
    assert(doa_blocks(EYE_AMBIENT,EYE_DOA,false,10000,0,2180));
    assert(!doa_blocks(EYE_AMBIENT,EYE_AMBIENT,true,10,0,2180));
    FILE *f=fopen(argv[1],"rb");
    partition_table_t p;
    assert(f && sizeof p==278 && !fseek(f,0x6000,SEEK_SET));
    assert(fread(&p,sizeof p,1,f)==1 && d1306_is_doa_v202(&p));
    p.user_code2_crc++;
    assert(!d1306_is_doa_v202(&p));
    fclose(f);
    puts("DOA decode, mapping, priority, 2180 ms, wrap, D1306 2.0.2: PASS");
    return 0;
}
