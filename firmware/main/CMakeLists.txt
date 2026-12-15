idf_component_register(
    SRC_DIRS . hardware factory_test
    INCLUDE_DIRS . hardware factory_test
)

littlefs_create_partition_image(res littlefs FLASH_IN_PROJECT)
