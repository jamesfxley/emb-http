# SPDX-License-Identifier: MIT
house_cxx_add_module_test(emb_http core
    NAME emb_http_umbrella_tests
    SOURCES emb_http_test.cpp
)

# The CMake version provides an independent check of the header constants.
house_cxx_version_definitions(emb_http_umbrella_tests emb_http PRIVATE)
