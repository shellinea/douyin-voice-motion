"""Run the D1306 2.0.2 and 2.0.3 speech state machine with simulated SDK inputs."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
mock = """
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <stdio.h>
typedef unsigned TickType_t;
typedef struct {int is_wake_up_flag, is_vad_on_flag;} CiasAiotRunParamTypedef;
CiasAiotRunParamTypedef gCiasAiotRunParam={1};
enum {CI_SS_PLAY_STATE, CI_SS_ALG_DOA_IS_BUSYING,
      CI_SS_WAKE_UP_START_INDEX_FOR_DOA, CI_SS_WAKE_UP_VALID_FRAME_LEN_FOR_DOA};
#define CI_SS_PLAY_STATE_PLAYING 1
#define pdMS_TO_TICKS(x) (x)
static int regs[4], reports;
static unsigned now;
static short frame;
static short get_decoded_frames(void) {return frame;}
static unsigned xTaskGetTickCount(void) {return now;}
static int ciss_get(int key) {return regs[key];}
static void ciss_set(int key,int value) {regs[key]=value;}
static void send_doa_report(void) {reports++;}
"""
cases = """
static void advance(int count) {
    for(int i=0;i<count;i++) {now+=10; frame++; doa_speech_poll();}
}
static void finish(void) {
    assert(regs[CI_SS_ALG_DOA_IS_BUSYING]);
    regs[CI_SS_ALG_DOA_IS_BUSYING]=0;
    g_current_doa_angle=110;
    g_doa_out_result_flag=1;
    doa_speech_poll();
}
int main(void) {
    for(int i=0;i<3;i++) {
        doa_speech_begin(); advance(20); finish();
        assert(reports==i+1);
    }
    puts("idle playback + advancing frames: 3/3 simulated reports");
    regs[CI_SS_PLAY_STATE]=1;
    doa_speech_begin();
    regs[CI_SS_PLAY_STATE]=0;
    advance(50);
    assert(!speech_doa_state && reports==3);
    puts("playback at VAD, then stop: no retry");
    doa_speech_begin(); advance(10);
    regs[CI_SS_PLAY_STATE]=1; advance(1);
    regs[CI_SS_PLAY_STATE]=0; advance(40);
    assert(!speech_doa_state && reports==3);
    puts("playback during acquisition: cancelled");
    doa_speech_begin(); now+=1010; doa_speech_poll();
    assert(!speech_doa_state && reports==3);
    puts("stalled decoder count: timeout");
    frame=120; doa_speech_begin(); frame=0; doa_speech_poll();
    assert(!speech_doa_state && reports==3);
    puts("simulated decoder counter reset: cancelled");
}
"""
retry = cases[:cases.index("    regs[CI_SS_PLAY_STATE]=1;")] + """
    // Replay COM4 VAD #30. Stop at +227 ms, first idle poll at +230.
    now=0; frame=100;
    regs[CI_SS_PLAY_STATE]=1;
    gCiasAiotRunParam.is_vad_on_flag=0;
    doa_speech_begin();
    gCiasAiotRunParam.is_vad_on_flag=1;
    advance(22);
    assert(!regs[CI_SS_ALG_DOA_IS_BUSYING]);
    regs[CI_SS_PLAY_STATE]=0;
    g_doa_out_result_flag=1; // cached wake-up result
    advance(9);
    assert(speech_start_frame==131 && now==310);
    advance(19);
    assert(!regs[CI_SS_ALG_DOA_IS_BUSYING]);
    advance(1);
    assert(regs[CI_SS_WAKE_UP_START_INDEX_FOR_DOA]==131);
    assert(regs[CI_SS_WAKE_UP_VALID_FRAME_LEN_FOR_DOA]==20);
    assert(!g_doa_out_result_flag);
    finish(); advance(100); assert(reports==4);
    puts("VAD #30: only post-stop frames, one new result PASS");

    // Playback never stops, or speech ends before fresh frames are ready.
    regs[CI_SS_PLAY_STATE]=1; doa_speech_begin(); advance(81);
    assert(!speech_doa_state);
    for(int n=0;n<2;n++) {
        regs[CI_SS_PLAY_STATE]=1; doa_speech_begin(); advance(5);
        regs[CI_SS_PLAY_STATE]=0; advance(n?15:2);
        gCiasAiotRunParam.is_vad_on_flag=0; advance(25);
        assert(!speech_doa_state && !regs[CI_SS_ALG_DOA_IS_BUSYING]);
        gCiasAiotRunParam.is_vad_on_flag=1;
    }
    regs[CI_SS_PLAY_STATE]=1; doa_speech_begin(); advance(2);
    regs[CI_SS_PLAY_STATE]=0; advance(5);
    regs[CI_SS_PLAY_STATE]=1; advance(1);
    regs[CI_SS_PLAY_STATE]=0; advance(7);
    assert(speech_doa_state==DOA_SETTLE);
    advance(4); regs[CI_SS_PLAY_STATE]=1; advance(1);
    assert(!speech_doa_state);
    doa_speech_begin(); gCiasAiotRunParam.is_wake_up_flag=0; advance(1);
    assert(!speech_doa_state && reports==4);
    gCiasAiotRunParam.is_wake_up_flag=1;
    now=UINT32_MAX-120; doa_speech_begin(); advance(5);
    regs[CI_SS_PLAY_STATE]=0; advance(29); finish(); assert(reports==5);
    regs[CI_SS_PLAY_STATE]=1; doa_speech_begin(); advance(5);
    regs[CI_SS_PLAY_STATE]=0; doa_speech_begin(); advance(20);
    finish(); assert(reports==6);
    puts("timeout, VAD end, playback restart, sleep, clock wrap, next round PASS");
}
"""
build = root / "build-test"
build.mkdir(exist_ok=True)
env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=str(build / "zig-global"),
           ZIG_LOCAL_CACHE_DIR=str(build / "zig-local"))
for version, test in (("2.0.2", cases), ("2.0.3", retry)):
    source = root / f"D1306_VER/doa-v{version}/source/app_doa/doa_app_handle.c"
    body = source.read_text(encoding="utf8")
    body = body[body.index("extern CiasAiotRunParamTypedef"):body.index("#if CLOUD_UART_PROTOCOL_EN")]
    with tempfile.TemporaryDirectory(dir=build) as tmp:
        src = Path(tmp) / "frontend.c"
        exe = src.with_suffix(".exe")
        src.write_text(mock + body + test, encoding="utf8")
        subprocess.run([root / "build-doa/host/ziglang/zig.exe", "cc", src, "-o", exe],
                       env=env, check=True)
        subprocess.run([exe], check=True)
