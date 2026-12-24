/* Portable checks for the same policy and version classifier used on S3. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "doa_focus.h"
#include "cias_ota_ver_check.h"
int main(int argc, char **argv) {
    assert(argc == 3);
    /* Deployment URL is intentionally not part of the public tests. */
    assert(D1306_DOA_PENDING == 5);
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
        assert(doa_blocks(3,EYE_DOA,true,start+t,start,2180)==(t<2180));
        assert(doa_blocks(4,EYE_DOA,true,start+t,start,2180)==(t<2180));
        for (int ch=1;ch<=5;ch++) if(ch!=3 && ch!=4)
            assert(!doa_blocks(ch,EYE_DOA,true,start+t,start,2180));
    }
    assert(doa_blocks(4,EYE_DOA,false,10000,0,2180));
    assert(!doa_blocks(3,EYE_EXPLICIT,true,10,0,2180));
    assert(!doa_blocks(4,EYE_AMBIENT,true,10,0,2180));
    doa_gate_t g = {0};
    doa_report(&g, 20, 10);
    doa_begin(&g, 11);
    assert(doa_poll(&g, 12, false) == -1 && doa_waiting(&g, 12));
    doa_report(&g, 30, 553);
    assert(doa_poll(&g, 555, false) == 30);
    assert(doa_waiting(&g, 734) && !doa_waiting(&g, 735));
    doa_report(&g, 140, 900);
    assert(doa_poll(&g, 902, true) == -1 && doa_poll(&g, 3000, false) == -1);
    doa_begin(&g, 31012);
    doa_report(&g, 100, 31566);
    assert(doa_poll(&g, 31570, false) == -1);
    doa_report(&g, 110, 31587);
    assert(doa_poll(&g, 31590, false) == 110);
    doa_report(&g, 90, 35000);
    assert(doa_poll(&g, 35034, false) == -1 && doa_poll(&g, 35035, false) == 90);
    doa_begin(&g, start);
    assert(doa_waiting(&g, start+899));
    assert(doa_poll(&g, start+900, false) == -1 && !doa_waiting(&g, start+900));
    // A second VAD overrides the previous hold even across the clock wrap.
    g = (doa_gate_t){0};
    doa_begin(&g, start);
    doa_report(&g, 20, start+100);
    assert(doa_poll(&g,start+100,false)==20);
    doa_begin(&g,start+400);
    assert(g.round==2);
    doa_report(&g,95,start+1290);
    assert(doa_poll(&g,start+1295,!doa_fresh_vad(&g,start+1295))==-1);
    assert(doa_poll(&g,start+1310,!doa_fresh_vad(&g,start+1310))==-1);
    assert(doa_poll(&g,start+1330,!doa_fresh_vad(&g,start+1330))==95);
    assert(!doa_fresh_vad(&g,start+1340));
    puts("VAD priority, stale angles, expression deadline, centre correction, timeout PASS");
    FILE *f=fopen(argv[1],"rb");
    partition_table_t p;
    assert(f && sizeof p==278 && !fseek(f,0x6000,SEEK_SET));
    assert(fread(&p,sizeof p,1,f)==1 && d1306_is_doa_v202(&p));
    assert(d1306_can_migrate(&p));
    p.user_code2_crc++;
    assert(!d1306_can_migrate(&p));
    assert(!d1306_is_doa_v202(&p));
    fclose(f);
    f=fopen(argv[2],"rb");
    assert(f && !fseek(f,0x6000,SEEK_SET) && fread(&p,sizeof p,1,f)==1);
    assert(d1306_can_migrate(&p) && !d1306_is_doa_v202(&p));
    // A relabelled original retains the same layout. A stale checksum
    // or changed partition must still fail.
    p.soft_ware_version=0x20003;
    assert(!d1306_can_migrate(&p));
    p.patitiontablechecksum += 3;
    assert(d1306_can_migrate(&p));
    p.user_code1_version++;
    p.patitiontablechecksum++;
    assert(d1306_can_migrate(&p));
    p.nv_data_size++;
    p.patitiontablechecksum++;
    assert(d1306_source_table_valid(&p) && !d1306_can_migrate(&p));
    p.nv_data_size--;
    p.patitiontablechecksum--;
    p.user_code1_status=0xff;
    assert(!d1306_can_migrate(&p));
    fclose(f);
    f=fopen("D1306_VER/doa-v2.0.3/D1306_doa_V2.0.3.bin","rb");
    assert(f && !fseek(f,0x8000,SEEK_SET) && fread(&p,sizeof p,1,f)==1);
    fclose(f);
    assert(d1306_is_doa_v203(&p) && !d1306_can_migrate(&p));
    p.soft_ware_version++;
    assert(!d1306_is_doa_v203(&p) && !d1306_can_migrate(&p));
    puts("DOA mapping, 2.0.0/2.0.2 -> 2.0.3, unknown and installed skip PASS");
    return 0;
}
