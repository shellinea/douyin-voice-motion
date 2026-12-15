set(requires esp_ringbuf json esp_http_client mbedtls qmsd_utils )

idf_component_register(
    SRC_DIRS .
    INCLUDE_DIRS include
    REQUIRES ${requires}
)
