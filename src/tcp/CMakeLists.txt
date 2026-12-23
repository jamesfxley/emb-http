# SPDX-License-Identifier: MIT
# The transport core is header-only: the transport interface and the pieces a
# transport adapter builds on.
add_library(emb_http_tcp INTERFACE)
add_library(emb_http::tcp ALIAS emb_http_tcp)

target_sources(emb_http_tcp INTERFACE
    FILE_SET HEADERS
    BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/include
    FILES
        include/emb_http/tcp/tcp_transport.hpp
        include/emb_http/tcp/connection_id.hpp
        # TransportBase is installed for downstream transport implementations.
        include/emb_http/tcp/transport_base.hpp
        include/emb_http/tcp/detail/completion_lock.hpp
        include/emb_http/tcp/detail/slot_table.hpp
        include/emb_http/tcp/detail/timeout_scheduler.hpp
)

target_include_directories(emb_http_tcp INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(emb_http_tcp INTERFACE cxx_std_20)

target_link_libraries(emb_http_tcp INTERFACE
    emb_http::config
    emb_http::util
)
