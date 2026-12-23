# SPDX-License-Identifier: MIT
add_library(emb_http_util INTERFACE)
add_library(emb_http::util ALIAS emb_http_util)

target_sources(emb_http_util INTERFACE
    FILE_SET HEADERS
    BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/include
    FILES
        include/emb_http/util/tx_ring.hpp
)

target_include_directories(emb_http_util INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(emb_http_util INTERFACE cxx_std_20)

# Public headers use emb_util::ring_index, FixedString and as_bytes, so
# consumers inherit emb_util.
target_link_libraries(emb_http_util INTERFACE emb_util::core)
