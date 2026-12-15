set(requires http_debug qmsd_utils qmsd_board audio_hal audio_board audio_stream audio_recorder esp-adf-libs esp_peripherals esp-dsp)

idf_component_register(
    SRC_DIRS .
    INCLUDE_DIRS include
    REQUIRES ${requires}
    PRIV_REQUIRES main qmsd_motor esp_timer
)
