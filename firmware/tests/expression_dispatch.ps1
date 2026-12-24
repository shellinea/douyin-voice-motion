param([string]$Zig = "$PSScriptRoot/../build-doa/host/ziglang/zig.exe")
$ErrorActionPreference = "Stop"
Push-Location "$PSScriptRoot/.."
try {
    New-Item -ItemType Directory -Force build-test | Out-Null
    $src = Get-Content -Raw -Encoding UTF8 components/ai/chat_continuous/chat_continuous.c
    function Export-DispatchFragment($name,$first,$after) {
        $i=$src.IndexOf($first)
        $j=$src.IndexOf($after,$i)
        $src.Substring($i,$j-$i) | Set-Content -Encoding utf8 "build-test/$name.inc"
    }
    Export-DispatchFragment motor_dispatch 'static MotorState motor_state =' '/**'
    Export-DispatchFragment motor_poll 'if (qmsd_motor_action_protected())' 'EventBits_t event = xEventGroupWaitBits(chat_event_group'
    Export-DispatchFragment vad_action 'if ((event & (CHAT_EVENT_SINGLE_CHAT_START | CHAT_EVENT_CONTINUOUS_CHAT_START)) &&' 'if (event & CHAT_EVENT_SINGLE_CHAT_END)'
    Export-DispatchFragment finish_dispatch '// Claim before stop_all' 'chat_cont_set_status(CHAT_STATUS_RESPONSE_FINISH)'
    $src = Get-Content -Raw -Encoding UTF8 components/qmsd_motor/runing_motor.c
    Export-DispatchFragment action_flags 'static unsigned queued_expressions;' '#define MOTOR_QUEUE_SIZE'
    Export-DispatchFragment action_select 'static bool motor_next_command(' 'static void motor_task(void* arg) {'
    Export-DispatchFragment action_submit 'bool qmsd_motor_queue_action(' '/* Profile poses'
    Export-DispatchFragment action_end 'if ((xTaskGetTickCount() - motor_ctrl.state_entry_tick) * portTICK_PERIOD_MS >= motor_ctrl.expression.duration)' 'case MOTOR_STATE_ERROR:  /*'
    & $Zig cc -Ibuild-test -Icomponents/qmsd_motor/include tests/action_priority.c -o build-test/action_priority.exe
    if ($LASTEXITCODE) {throw 'action priority compile failed'}
    & ./build-test/action_priority.exe
    if ($LASTEXITCODE) {throw 'action priority test failed'}
    $src = Get-Content -Raw -Encoding UTF8 components/ai/aiha_audio/aiha_http_allinone.c
    Export-DispatchFragment capture 'static bool capture_expression(' 'static void aiha_http_allinone_update_with_rsp'
    & $Zig cc -Ibuild-test -Icomponents/qmsd_motor/include tests/expression_dispatch.c -o build-test/expression_dispatch.exe
    if ($LASTEXITCODE) {throw 'dispatch compile failed'}
    & ./build-test/expression_dispatch.exe
    if ($LASTEXITCODE) {throw 'dispatch failed'}
} finally { Pop-Location }
