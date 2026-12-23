# SPDX-License-Identifier: MIT
house_cxx_add_module_test(emb_http bench
    SOURCES
        bench_routes_test.cpp
        fake_platform.hpp
        json_writer_test.cpp
    LIBRARIES emb_http::bench emb_http::testing
)
