idf_component_register(
    SRC_DIRS . hardware factory_test
    INCLUDE_DIRS . hardware factory_test
)

littlefs_create_partition_image(res littlefs FLASH_IN_PROJECT)

if(D1306_TABLE_ONLY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE D1306_TABLE_ONLY=1)
endif()
