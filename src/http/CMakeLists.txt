# SPDX-License-Identifier: MIT
add_library(emb_http_http STATIC
    http_service.cpp
)
add_library(emb_http::http ALIAS emb_http_http)

set(EMB_HTTP_PUBLIC_HEADERS
    include/emb_http/http/detail/body_source.hpp
    include/emb_http/http/detail/default_handlers.hpp
    include/emb_http/http/http_parser.hpp
    include/emb_http/http/detail/keep_alive.hpp
    include/emb_http/http/detail/parsing.hpp
    include/emb_http/http/detail/pending_pool.hpp
    include/emb_http/http/detail/response_writer.hpp
    include/emb_http/http/headers.hpp
    include/emb_http/http/http_service.hpp
    include/emb_http/http/message.hpp
    include/emb_http/http/route_table.hpp
)

target_sources(emb_http_http PUBLIC
    FILE_SET HEADERS
    BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/include
    FILES ${EMB_HTTP_PUBLIC_HEADERS}
)

# Version facts and the umbrella include path are private. The core target
# depends on this module.
house_cxx_version_definitions(emb_http_http emb_http PRIVATE)

target_include_directories(emb_http_http PRIVATE
    $<BUILD_INTERFACE:${EMB_HTTP_PUBLIC_INCLUDE_DIR}>
)

target_include_directories(emb_http_http PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(emb_http_http PUBLIC cxx_std_20)

target_link_libraries(emb_http_http PUBLIC
    emb_http::config
    emb_http::util
    emb_http::tcp
)

target_link_libraries(emb_http_http PRIVATE
    emb_http_strict
)
