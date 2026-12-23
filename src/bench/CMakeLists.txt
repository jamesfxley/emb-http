# SPDX-License-Identifier: MIT
add_library(emb_http_bench STATIC
    bench.cpp
    json_writer.cpp
)
add_library(emb_http::bench ALIAS emb_http_bench)

target_sources(emb_http_bench PUBLIC
    FILE_SET HEADERS
    BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/include
    FILES
        include/emb_http/bench/bench.hpp
        include/emb_http/bench/platform.hpp
)

# The JSON writer is private to the library and is not installed.
target_sources(emb_http_bench PRIVATE
    include/emb_http/bench/detail/json_writer.hpp
)

target_include_directories(emb_http_bench PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(emb_http_bench PUBLIC cxx_std_20)

# The bench serves routes on an HttpService and formats with emb_util's fixed
# strings, so consumers inherit both.
target_link_libraries(emb_http_bench PUBLIC
    emb_http::config
    emb_http::util
    emb_http::http
)

target_link_libraries(emb_http_bench PRIVATE
    emb_http_strict
)
