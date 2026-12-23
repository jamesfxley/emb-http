# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.26)

include(cmake/house_bootstrap.cmake)

project(emb_http VERSION 0.1.1 LANGUAGES CXX)

house_cxx_common_settings(${CMAKE_CROSSCOMPILING})

# Every compiled source is owned, so -Werror applies to all of them.
house_cxx_add_strict_target(emb_http_strict)

# Profile definitions propagate through emb_http_config because they
# determine consumer class layouts. An unknown value fails configure.
house_cxx_declare_enum_option(EMB_HTTP NAME PROFILE
    DEFAULT default VALUES default p8-rp2350
    DOC "emb-http sizing profile")

# Sanitizers are set before creating GoogleTest so both sides of library
# boundaries are instrumented.
house_cxx_enable_sanitizers(EMB_HTTP)

# Options are declared before subdirectories read them.
house_cxx_declare_tests_option(EMB_HTTP)

# Fuzzing is declared here so unsupported configurations report why it is
# unavailable.
house_cxx_declare_fuzzers_option(EMB_HTTP)

# The cross probe links the library freestanding and supplies the footprint
# image (AR-15). It defaults on only for a top-level cross build.
house_cxx_declare_probe_option(EMB_HTTP)

# The probe's claim covers the library sources, so they compile as the probe
# does, without exceptions or RTTI (AR-15).
if(EMB_HTTP_ENABLE_FIRMWARE_PROBE)
    add_compile_options(
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)
endif()

# The top-level project owns package exports.
house_cxx_declare_install_option(EMB_HTTP)

# Exported targets need their dependencies in an export set, so dependency
# install rules are enabled before fetching.
house_cxx_propagate_install(EMB_HTTP EMB_UTIL)
house_cxx_dependency(emb_util
    REPOSITORY https://github.com/jamesfxley/emb-util.git
    REVISION b950047e8ec6e2a2aebb04c59d82ff333abc47f6)
house_cxx_make_available(emb_util)

add_subdirectory(src)

if(EMB_HTTP_ENABLE_TESTS)
    house_cxx_enable_gtest()
    add_subdirectory(tests)
endif()

if(EMB_HTTP_ENABLE_FIRMWARE_PROBE)
    add_subdirectory(tests/firmware)
endif()

if(EMB_HTTP_ENABLE_INSTALL)
    # house_cxx_install_package strips the namespace prefix so imported
    # targets match source targets. The test double is exported for
    # downstream tests.
    house_cxx_install_package(
        PACKAGE emb_http VERSION ${PROJECT_VERSION}
        NAMESPACE emb_http
        TARGETS
            emb_http_strict
            emb_http_core
            emb_http_config
            emb_http_util
            emb_http_tcp
            emb_http_http
            emb_http_bench
            emb_http_testing
        DEPENDS emb_util
    )
endif()
