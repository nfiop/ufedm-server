cmake_minimum_required(VERSION 3.20)

include(FetchContent)

set(LIBUV_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(LIBUV_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(LIBUV_BUILD_TESTS OFF CACHE BOOL "" FORCE)

# Don't re-download libuv everytime.
set(FETCHCONTENT_FULLY_DISCONNECTED OFF)

FetchContent_Declare(
    libuv
    GIT_REPOSITORY https://github.com/libuv/libuv.git
    GIT_TAG v1.51.0
    GIT_SHALLOW TRUE
)

FetchContent_MakeAvailable(libuv)
