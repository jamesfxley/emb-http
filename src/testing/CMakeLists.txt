# SPDX-License-Identifier: MIT
add_library(emb_http_testing STATIC
    fake_tcp_transport.cpp
)

add_library(emb_http::testing ALIAS emb_http_testing)

target_sources(emb_http_testing PUBLIC
    FILE_SET HEADERS
    BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/include
    FILES
        include/emb_http/testing/fake_tcp_transport.hpp
        include/emb_http/testing/service_harness.hpp
        include/emb_http/testing/detail/client_sim.hpp
)

target_include_directories(emb_http_testing PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_link_libraries(emb_http_testing PUBLIC
    emb_http::config
    emb_http::tcp
    emb_http::http
)

target_compile_features(emb_http_testing PUBLIC cxx_std_20)

target_link_libraries(emb_http_testing PRIVATE
    emb_http_strict
)
