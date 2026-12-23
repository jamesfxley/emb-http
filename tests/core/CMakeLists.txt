# SPDX-License-Identifier: MIT
house_cxx_add_module_test(emb_http core
    SOURCES emb_http_test.cpp
)

# The host test compares header constants with the CMake version, not copied
# literals. Definitions on core would leak build-time values into consumers.
house_cxx_version_definitions(emb_http_core_tests emb_http PRIVATE)
