set(requires driver esp_timer)
set(QMSD_MOTOR_INCLUDE_DIRS ".")

if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/include")
    list(APPEND QMSD_MOTOR_INCLUDE_DIRS "include")
endif()

# 预编译库路径：
# components/qmsd_motor/lib/<idf_target>/libqmsd_motor.a
# set(QMSD_MOTOR_PREBUILT_LIB
#     "${CMAKE_CURRENT_LIST_DIR}/lib/${IDF_TARGET}/libqmsd_motor.a")

if(EXISTS "${QMSD_MOTOR_PREBUILT_LIB}")
    message(STATUS "qmsd_motor: using prebuilt static library: ${QMSD_MOTOR_PREBUILT_LIB}")

    # 仅暴露对外接口头文件，源码不再参与编译
    idf_component_register(
        INCLUDE_DIRS ${QMSD_MOTOR_INCLUDE_DIRS}
        REQUIRES ${requires}
    )

    # 链接预编译静态库
    add_prebuilt_library(qmsd_motor_prebuilt "${QMSD_MOTOR_PREBUILT_LIB}"
        REQUIRES ${requires})
    target_link_libraries(${COMPONENT_LIB} INTERFACE qmsd_motor_prebuilt)
else()
    message(STATUS "qmsd_motor: prebuilt library not found, build from source")

    idf_component_register(
        SRC_DIRS .
        INCLUDE_DIRS ${QMSD_MOTOR_INCLUDE_DIRS}
        REQUIRES ${requires}
    )
endif()
