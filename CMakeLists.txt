cmake_minimum_required(VERSION 3.20)

project(ImNANDConnector C)

# Order does matter here - for example, Jansson cmake file uses
# a definition from ufedmd cmake file.
include (libs/ufedmd.cmake)
include (libs/uv.cmake)
include (libs/nghttp2.cmake)
include (libs/inih.cmake)
include (libs/qcbor.cmake)
include (libs/jansson.cmake)

set(UFEDMD_EXTERNAL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/libs/ufedmd)
set(UFEDMD_SRC_DIR ${UFEDMD_EXTERNAL_DIR}/src)

message(STATUS "C compiler: ${CMAKE_C_COMPILER}")
message(STATUS "System: ${CMAKE_SYSTEM_NAME}")

set(SERVER_SOURCES server/main.c
            server/params.c
            server/endpoint.c
            server/hotplug_queue.c
            server/server.c
            server/config/ini_parse.c
            server/config/parser.c
            server/platform/platform.c
            server/platform/nand_device.c
            server/platform/demo/backing.c
            server/platform/demo/main.c
            server/platform/pid_lock.c)

set(COMMON_SOURCES common/fixed_list.c common/parse_int.c common/uuid.c)

set(EXTERNAL_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/libs/os-lock/lock.c)

if(WIN32)
    set(PLATFORM_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/server/platform/win32/main.c)
    set(PLATFORM_LIBRARIES bcrypt)
    # NGHTTP2_STATICLIB is apparently needed for Windows static linking.
    set(PLATFORM_DEFINITIONS NGHTTP2_STATICLIB)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(PLATFORM_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/server/platform/linux/main.c)
    set(PLATFORM_LIBRARIES "")
    set(PLATFORM_DEFINITIONS "")
else()
    message(FATAL_ERROR "Unsupported platform: ${CMAKE_SYSTEM_NAME}")
endif()

add_executable(ImNANDConnector ${SERVER_SOURCES}
                               ${EXTERNAL_SOURCES}
                               ${PLATFORM_SOURCES}
                               ${COMMON_SOURCES})

# We don't include jansson or ufedm-dev - these are dependencies of ufedmd
# and therefore are built as well.
add_dependencies(ImNANDConnector ufedmd inih uv_a nghttp2)

target_compile_options(ImNANDConnector PRIVATE -Wall -Wextra -Werror)

target_include_directories(ImNANDConnector PRIVATE 
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/jansson/src
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/os-lock
        ${UFEDMD_SRC_DIR}
        ${UFEDMD_LIB_JANSSON_INCLUDE_DIR}
        ${UFEDM_DEV_LIB_INCLUDE_DIR}
        ${NGHTTP2_INCLUDE_DIR}
        ${QCBOR_INCLUDE_DIR})

# Sadly, order does matter here too... ufedmd needs jansson so it appears
# after it. And ufedmd needs ufedm-dev too.
set(BASE_LIBRARIES uv_a 
                   inih
                   nghttp2
                   QCBOR 
                   ${UFEDMD_LIB_ARCHIVE}
                   jansson
                   ${UFEDM_DEV_LIBRARY})

target_link_libraries(ImNANDConnector PRIVATE ${BASE_LIBRARIES} ${PLATFORM_LIBRARIES})
target_compile_definitions(ImNANDConnector PRIVATE ${PLATFORM_DEFINITIONS})

target_link_options(ImNANDConnector PRIVATE -static)

# Optional: debug build support
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_compile_options(ImNANDConnector PRIVATE -O0 -g)
endif()
