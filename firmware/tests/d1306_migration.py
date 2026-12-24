"""Run the available D1306 SDK partition algorithm against local images in RAM.
No hardware, network, actual bootloader, or power-loss recovery is emulated.
"""
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
sdk = root / 'build-d203'
app = sdk / 'projects/offline_asr_alg_pro_sample/app'
ota = app / 'app_ota'
out = root / 'build-test/migration'
out.mkdir(exist_ok=True, parents=True)
zig = sys.argv[1] if len(sys.argv)>1 else root/'build-doa/host/ziglang/zig.exe'

def section(path, start, stop):
    text = path.read_text(encoding='utf8')
    i = text.index(start)
    return text[i:text.index(stop,i)]

config = section(ota/'ota_config.h','#define OTA_DEVICE_13XX','extern partition_check_t')
checksum = section(sdk/'components/flash_control/flash_control_src/ci_flash_data_info.c',
                   'uint16_t get_partition_table_crc(', '\n#endif')
logic = section(ota/'ota_fun.c','static uint16_t get_partition_crc(', 'void recover_partition_table()')
flags = (app/'app_main/user_config.h').read_text(encoding='utf8')
assert '#define OTA_SEQUENTIAL_UPGRADE       0' in flags
assert '#define CI_OTA_ENABLE                1' in flags
(out/'config.inc').write_text(config,encoding='utf8')
(out/'sdk.inc').write_text(checksum+'\n'+logic,encoding='utf8')
# SDK casts unaligned fields of its packed 17-byte records to uint32_t*.
# Host tests cover the algorithm only, not target alignment or timing.
exe = out/'migration.exe'
subprocess.run([zig,'cc','-O0','-fno-sanitize=alignment','-fno-strict-aliasing','-Wno-incompatible-pointer-types',
                '-Wno-pointer-sign','-I'+str(out),'-Icomponents/cias_ota_protocol',
                'tests/d1306_migration.c','-o',exe],cwd=root,check=True)
for source in ['D1306_base.bin','doa-v2.0.2/D1306_doa_V2.0.2.bin']:
    print(source,flush=True)
    subprocess.run([exe,'D1306_VER/'+source,'D1306_VER/doa-v2.0.3/D1306_doa_V2.0.3.bin'],
                   cwd=root,check=True)
