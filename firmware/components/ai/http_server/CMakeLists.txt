set(requires esp_http_client json qmsd_iothub nvs_flash qmsd_board)



idf_component_register(
	SRC_DIRS .
    INCLUDE_DIRS .
    REQUIRES ${requires}
)
