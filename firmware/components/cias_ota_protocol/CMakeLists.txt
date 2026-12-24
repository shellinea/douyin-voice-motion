set(requires "driver" esp_http_client qmsd_utils storage_nvs ai mbedtls)

idf_component_register(
	SRC_DIRS .
    INCLUDE_DIRS .
    REQUIRES ${requires}
)

idf_build_get_property(python PYTHON)
# Release and Lab share components via a junction, not D1306_VER.
set(image_root "${CMAKE_CURRENT_LIST_DIR}/../..")
if(NOT EXISTS "${image_root}/D1306_VER" AND EXISTS "${image_root}/../D1306_VER")
    set(image_root "${image_root}/..")
endif()
set(image "${image_root}/D1306_VER/doa-v2.0.3/D1306_doa_V2.0.3.bin")
set(generator "${CMAKE_CURRENT_LIST_DIR}/packet_hashes.py")
set(hashes "${CMAKE_CURRENT_BINARY_DIR}/d1306_packets.h")
add_custom_command(OUTPUT "${hashes}"
    COMMAND "${python}" "${generator}" "${image}" "${hashes}"
    DEPENDS "${generator}" "${image}" VERBATIM)
target_sources(${COMPONENT_LIB} PRIVATE "${hashes}")
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

if(D1306_TABLE_ONLY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE D1306_TABLE_ONLY=1)
endif()
