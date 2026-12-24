param([string]$Zig = "$PSScriptRoot/../build-doa/host/ziglang/zig.exe")
$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot/.."
try {
    $out = 'build-test/listen'
    New-Item -ItemType Directory -Force "$out/freertos" | Out-Null
    '#pragma once' | Set-Content -Encoding ascii "$out/freertos/FreeRTOS.h"
    @"
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
"@ | Set-Content -Encoding ascii "$out/freertos/portmacro.h"
    $motor = 'components/qmsd_motor'
    $types = Get-Content -Raw -Encoding UTF8 "$motor/include/qmsd_motor.h"
    $start = $types.IndexOf('typedef struct {')
    $end = $types.IndexOf('} Servo_status_t;') + '} Servo_status_t;'.Length
    $types.Substring($start,$end-$start) | Set-Content -Encoding ascii "$out/servo_types.inc"
    $code = Get-Content -Raw -Encoding UTF8 "$motor/qmsd_motor.c"
    $start = $code.IndexOf('static bool blink_blocks_control(')
    $end = $code.IndexOf('static void servo_sequence_task(', $start)
    $code.Substring($start,$end-$start) | Set-Content -Encoding ascii "$out/listen_brow.inc"
    $start = $code.IndexOf('// Phase 2:', $end)
    $end = $code.IndexOf('vTaskDelay(10 / portTICK_PERIOD_MS)', $start)
    $end = $code.LastIndexOf('}', $end)
    $code.Substring($start,$end-$start) | Set-Content -Encoding ascii "$out/listen_step.inc"
    foreach ($test in 'listen','listen_brow','continuous_doa','gaze') {
        & $Zig cc "-I$motor/include" "-I$out" "tests/$test.c" "$motor/listen_rhythm.c" -o "$out/$test.exe"
        if ($LASTEXITCODE) {throw "compile failed for $test"}
        & "./$out/$test.exe"
        if ($LASTEXITCODE) {throw "test failed for $test"}
    }
} finally {
    Pop-Location
}
