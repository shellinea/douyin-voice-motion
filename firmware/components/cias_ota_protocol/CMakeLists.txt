set(requires "driver" esp_http_client qmsd_utils storage_nvs ai)

idf_component_register(
	SRC_DIRS .
    INCLUDE_DIRS .
    REQUIRES ${requires}
)
