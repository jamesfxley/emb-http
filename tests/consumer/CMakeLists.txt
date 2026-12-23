# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.26)
project(emb_http_consumer_smoke LANGUAGES CXX)

# The installed package supplies profile definitions. The smoke test must be
# excluded by .lintignore because it has no entry in the merged compile
# database.
find_package(emb_http REQUIRED)

add_executable(consumer_smoke consumer_smoke.cxx)

# Naming each exported target detects a missing export, including the shipped
# test double.
target_link_libraries(consumer_smoke PRIVATE
    emb_http::core
    emb_http::config
    emb_http::util
    emb_http::tcp
    emb_http::http
    emb_http::bench
    emb_http::testing
)

target_compile_features(consumer_smoke PRIVATE cxx_std_20)
