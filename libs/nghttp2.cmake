cmake_minimum_required(VERSION 3.20)

include(ExternalProject)

set(NGHTTP2_SOURCE_DIR
    "${CMAKE_CURRENT_LIST_DIR}/nghttp2"
)

set(NGHTTP2_INSTALL_DIR
    "${CMAKE_CURRENT_BINARY_DIR}/nghttp2-install"
)

set(NGHTTP2_LIBRARY
    "${NGHTTP2_INSTALL_DIR}/lib/libnghttp2.a"
)

set(NGHTTP2_INCLUDE_DIR
    "${NGHTTP2_INSTALL_DIR}/include"
)

ExternalProject_Add(nghttp2_external
    SOURCE_DIR "${NGHTTP2_SOURCE_DIR}"
    BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/nghttp2-build"

    CMAKE_ARGS
        "-DCMAKE_INSTALL_PREFIX=${NGHTTP2_INSTALL_DIR}"
        "-DCMAKE_BUILD_TYPE=Release"
        "-DENABLE_LIB_ONLY=ON"
        "-DENABLE_APP=OFF"
        "-DENABLE_HPACK_TOOLS=OFF"
        "-DENABLE_EXAMPLES=OFF"
        "-DENABLE_ASIO_LIB=OFF"
        "-DENABLE_FAILMALLOC=OFF"
        "-DBUILD_STATIC_LIBS=ON"
        "-DBUILD_SHARED_LIBS=OFF"
        "-DENABLE_WERROR=OFF"
        "-DWITH_LIBXML2=OFF"
        "-DWITH_JEMALLOC=OFF"
        "-DWITH_LIBBPF=OFF"
        "-DENABLE_HTTP3=OFF"

    BUILD_BYPRODUCTS
        "${NGHTTP2_INSTALL_DIR}/${CMAKE_INSTALL_LIBDIR}/libnghttp2.a"

    INSTALL_DIR "${NGHTTP2_INSTALL_DIR}"
)

add_library(nghttp2 STATIC IMPORTED GLOBAL)

set_target_properties(nghttp2 PROPERTIES
    IMPORTED_LOCATION
        "${NGHTTP2_INSTALL_DIR}/${CMAKE_INSTALL_LIBDIR}/libnghttp2.a"
)

add_dependencies(nghttp2 nghttp2_external)
