#include "audio_recorder_user.h"
#include "audio_pipeline.h"
#include "esp_log.h"
#include "wav_decoder.h"
#include "qmsd_utils.h"

#include "ringbuf.h"

#define TAG "audio.recorder"

audio_rec_mode_t rec_mode_now = AUDIO_REC_MODE_NONE;

void audio_recorder_task(void* arg) {

}

void audio_recorder_start_mode(audio_rec_mode_t mode) {
    
}

bool audio_recorder_get_wakeup() {
    return false;
}

void audio_recorder_read_start(uint8_t vad_detect, uint8_t rms_detect) {

}

void audio_recorder_read_end() {

}

vad_detect_status_t audio_recorder_vad_detect_status() {
    return 1;
}

void audio_recorder_read_set_cb(audio_data_in_fun_t cb) {

}