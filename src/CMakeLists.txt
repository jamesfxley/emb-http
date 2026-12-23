# SPDX-License-Identifier: MIT
set(EMB_HTTP_PUBLIC_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include)

add_subdirectory(config)
add_subdirectory(util)
add_subdirectory(tcp)
add_subdirectory(http)
add_subdirectory(bench)
add_subdirectory(testing)

add_library(emb_http_core INTERFACE)
add_library(emb_http::core ALIAS emb_http_core)

target_sources(emb_http_core INTERFACE
    FILE_SET HEADERS
    BASE_DIRS ${EMB_HTTP_PUBLIC_INCLUDE_DIR}
    FILES
        ${EMB_HTTP_PUBLIC_INCLUDE_DIR}/emb_http/emb_http.hpp
)

target_include_directories(emb_http_core INTERFACE
    $<BUILD_INTERFACE:${EMB_HTTP_PUBLIC_INCLUDE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(emb_http_core INTERFACE cxx_std_20)

target_link_libraries(emb_http_core INTERFACE
    emb_http::config
    emb_http::util
    emb_http::tcp
    emb_http::http
)
