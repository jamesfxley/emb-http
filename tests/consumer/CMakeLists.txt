# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.26)
project(emb_http_consumer_smoke LANGUAGES CXX)

# house_cxx_strict_consumer comes from House's modules, which the consumer gate
# adds to CMAKE_MODULE_PATH. A configuration by hand passes
# -DCMAKE_MODULE_PATH=<checkout>/infra/cxx/cmake.
include(house_consumer)

# The installed package supplies profile definitions. The smoke test must be
# excluded by .lintignore because it has no entry in the merged compile
# database.
find_package(emb_http CONFIG REQUIRED)

# A host consumer runs. A cross consumer has no runtime to link against, so it
# is compiled and not linked, and nothing runs it.
if(CMAKE_CROSSCOMPILING)
    add_library(consumer_smoke OBJECT consumer_smoke.cxx)
else()
    add_executable(consumer_smoke consumer_smoke.cxx)
endif()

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

# The source asserts that the installed headers carry the version of the package
# that was found.
target_compile_definitions(consumer_smoke PRIVATE
    EMB_HTTP_FOUND_VERSION_MAJOR=${emb_http_VERSION_MAJOR}
    EMB_HTTP_FOUND_VERSION_MINOR=${emb_http_VERSION_MINOR}
    EMB_HTTP_FOUND_VERSION_PATCH=${emb_http_VERSION_PATCH}
)

# Warnings fail here, in installed headers too, because .lintignore excludes
# this unit from clang-tidy.
house_cxx_strict_consumer(consumer_smoke)
