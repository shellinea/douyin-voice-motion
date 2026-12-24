param([string]$Zig = "$PSScriptRoot/../build-doa/host/ziglang/zig.exe")
$ErrorActionPreference = "Stop"
Push-Location "$PSScriptRoot/.."
try {
    New-Item -ItemType Directory -Force build-test | Out-Null
    $source = Get-Content -Raw -Encoding UTF8 components/ai/aiha_audio/aiha_http_allinone.c
    $begin = $source.IndexOf('bool aiha_allinone_req_get_expression(')
    $end = $source.IndexOf('allinone_status_t aiha_allinone_get_status', $begin)
    $source.Substring($begin, $end-$begin) | Set-Content -Encoding ASCII build-test/claim.inc
    $motor = Get-Content -Raw -Encoding UTF8 components/qmsd_motor/qmsd_motor_expression.c
    $begin = $motor.IndexOf('static uint16_t get_speech_for_expression(void)')
    $end = $motor.IndexOf('void servo_Sleep2_sequence(void)', $begin)
    $motor.Substring($begin, $end-$begin) | Set-Content -Encoding UTF8 build-test/reference_moves.inc
    $ctrl = Get-Content -Raw -Encoding UTF8 components/qmsd_motor/qmsd_motor.c
    $types = Get-Content -Raw -Encoding UTF8 components/qmsd_motor/include/qmsd_motor.h
    $begin = $types.IndexOf('typedef struct {')
    $end = $types.IndexOf('} Servo_status_t;') + '} Servo_status_t;'.Length
    $types.Substring($begin,$end-$begin) | Set-Content -Encoding UTF8 build-test/sync_types.inc
    $begin = $ctrl.IndexOf('static bool focus_poll(')
    $end = $ctrl.IndexOf('static portMUX_TYPE tag_lock', $begin)
    $focus = $ctrl.Substring($begin,$end-$begin)
    $begin = $ctrl.IndexOf('static void tag_channel(')
    $end = $ctrl.IndexOf('static void apply_listen_brow(', $begin)
    ($focus + $ctrl.Substring($begin,$end-$begin)) | Set-Content -Encoding UTF8 build-test/sync_jaw.inc
    foreach ($test in 'standalone_tag','reply_tag','face_motion','sync_jaw','face','smile','speech_face') {
        & $Zig cc -Icomponents/qmsd_motor/include -Ibuild-test "tests/$test.c" -o "build-test/$test.exe"
        if ($LASTEXITCODE) {throw "compile failed for $test"}
        & "./build-test/$test.exe"
        if ($LASTEXITCODE) {throw "test failed for $test"}
    }
} finally {
    Pop-Location
}
