# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

# Windows 下 ai 等组件依赖的 include 路径过多，单条 gcc 命令超过 8191 字符上限
# 会报 CreateProcess failed；强制 ninja 用 rsp 响应文件传递编译参数
if(CMAKE_HOST_WIN32)
    set(CMAKE_NINJA_FORCE_RESPONSE_FILE 1 CACHE INTERNAL "")
endif()

# In a user project, you can move the This SDK to the same project and rename it to 'qmsd_esp32_sdk'
set(ENV{QMSD_8MS_PATH} ${CMAKE_SOURCE_DIR}/qmsd_esp32_sdk)

if(NOT DEFINED ENV{QMSD_8MS_PATH})
    get_filename_component(QMSD_8MS_PATH "${CMAKE_SOURCE_DIR}/../.." ABSOLUTE)
    set(ENV{QMSD_8MS_PATH} ${QMSD_8MS_PATH})
endif()

if(NOT DEFINED ENV{ADF_PATH})
    set(ENV{ADF_PATH} "/home/zwt/esp/esp-adf")
endif()

# 版本号 2025-07-28  v1.0.1 大机器人
# 版本号 2025-08-15  v1.0.3 大机器人
# 版本号 2025-09-11  v1.0.4 大机器人
# 版本号 2025-09-15  v1.0.5 大机器人
# 版本号 2025-09-16  v1.0.7 大机器人
# 版本号 2025-10-29  v1.0.8 大机器人
# 版本号 2025-10-30  v1.0.9 大机器人
# 版本号 2025-10-30  v1.0.10 大机器人
# 版本号 2025-11-10  v1.1.2 大机器人
# 版本号 2025-11-13  v1.1.3 大机器人
# 版本号 2025-11-25  v1.1.6 大机器人
# 版本号 2025-12-01  v1.1.7 大机器人
# 版本号 2025-12-01  v1.1.8 大机器人
# 版本号 2025-12-01  v1.1.9 大机器人
# 版本号 2025-12-02  v1.2.0 大机器人
# 版本号 2025-12-04  v1.2.1 大机器人
# 版本号 2025-12-15  v1.2.2 大机器人
# 版本号 2025-12-17  v1.2.3 大机器人
# 版本号 2025-12-19  v1.2.4 大机器人
# 版本号 2025-12-19  v1.2.5 大机器人
# 版本号 2025-12-25  v1.2.6 大机器人
# 版本号 2025-12-31  v1.2.7 大机器人
# 版本号 2026-01-07  v1.2.8 大机器人
# 版本号 2026-01-07  v1.2.9 大机器人
# 版本号 2026-01-07  v1.3.0 大机器人
# 版本号 2026-01-28  v1.3.1 大机器人
# 版本号 2026-04-16  v1.3.2 大机器人
# 版本号 2026-05-26  v1.3.3 大机器人
# 版本号 2026-09-15  v1.4.0 大机器人
# 版本号 2026-11-09  v1.4.3 大机器人
set(SOFT_VERSION "v1.4.1")
add_definitions(-DSOFT_VERSION="${SOFT_VERSION}")


include($ENV{ADF_PATH}/CMakeLists.txt)
include($ENV{QMSD_8MS_PATH}/component.cmake)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(s3xrobot)
