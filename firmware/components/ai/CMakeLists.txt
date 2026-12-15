set(requires storage_nvs cias_ota_protocol qmsd_motor qmsd_utils qmsd_board audio_hal audio_board audio_stream audio_recorder esp-adf-libs esp_peripherals esp-dsp esp_ringbuf json esp_http_client mbedtls qmsd_protocols qmsd_network app_update esp_https_ota)

idf_component_register(
    SRC_DIRS aiha_audio chat_continuous cmd_match http_debug qmsd_audio http_server live_comment
    INCLUDE_DIRS aiha_audio/include chat_continuous cmd_match  http_debug qmsd_audio/include http_server live_comment
    REQUIRES ${requires}
    PRIV_REQUIRES main
)
