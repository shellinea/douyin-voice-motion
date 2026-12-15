set(requires aiha_audio qmsd_audio )

idf_component_register(
	SRC_DIRS .
    INCLUDE_DIRS .
    REQUIRES ${requires}
)
