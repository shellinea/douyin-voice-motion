param([string]$Zig='zig')
$ErrorActionPreference='Stop'
Set-Location "$PSScriptRoot/.."
$out='build-test/stream'
New-Item -ItemType Directory -Force $out | Out-Null
$image='D1306_VER/doa-v2.0.3/D1306_doa_V2.0.3.bin'
python components/cias_ota_protocol/packet_hashes.py $image "$out/d1306_packets.h"
if ($LASTEXITCODE) {exit $LASTEXITCODE}
$src=Get-Content -Raw -Encoding UTF8 components/cias_ota_protocol/cias_ota.c
$start=$src.LastIndexOf('typedef struct {', $src.IndexOf('} ota_stream_t;'))
$src.Substring($start) | Set-Content -Encoding ascii "$out/stream-under-test.inc"
& $Zig cc "-I$out" tests/stream.c -lbcrypt -o "$out/stream.exe"
if ($LASTEXITCODE) {exit $LASTEXITCODE}
& "$out/stream.exe" $image 'D1306_VER/doa-v2.0.2/D1306_doa_V2.0.2.bin'
exit $LASTEXITCODE
