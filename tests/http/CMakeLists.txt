# SPDX-License-Identifier: MIT
house_cxx_add_module_test(emb_http http
    SOURCES
        http_headers_test.cpp
        http_response_test.cpp
        http_route_table_test.cpp
        http_parsing_test.cpp
        http_parser_test.cpp
        http_service_test.cpp
        http_deferred_test.cpp
    LIBRARIES emb_http::testing emb_util::heap emb_util::testing
)

# Compile failures. The probe source builds normally here, so that it is known
# to be sound. A refusal test builds it again with PROBE defined, which selects
# one statement that must fail to compile for the reason EXPECT names.
add_library(emb_http_http_refusal_probe OBJECT refusal_probe.cpp)
target_link_libraries(emb_http_http_refusal_probe PRIVATE
    emb_http_strict emb_http::http)

function(emb_http_http_refusal NAME PROBE EXPECT)
    house_cxx_add_refusal_test(${NAME} PACKAGE emb_http
        SOURCE refusal_probe.cpp DEFINITIONS PROBE=${PROBE}
        LIBRARIES emb_http::http EXPECT "${EXPECT}")
endfunction()

# GCC and Clang word the start of a deprecation differently and end it alike.
emb_http_http_refusal(emb_http_refuses_former_headers_name 1
    "is deprecated: use HttpHeaders")
emb_http_http_refusal(emb_http_refuses_former_response_name 2
    "is deprecated: use HttpResponse")
emb_http_http_refusal(emb_http_refuses_former_request_view_name 3
    "is deprecated: use HttpRequestView")
emb_http_http_refusal(emb_http_former_headers_name_is_the_new_type 4
    "HTTPHeaders is HttpHeaders")
emb_http_http_refusal(emb_http_former_response_name_is_the_new_type 5
    "HTTPResponse is HttpResponse")
emb_http_http_refusal(emb_http_former_request_view_name_is_the_new_type 6
    "HTTPRequestView is HttpRequestView")
# GCC does not report a discarded result of a virtual call that it cannot
# resolve statically, so a call through the interface is refused by Clang only.
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    emb_http_http_refusal(emb_http_refuses_discarded_listen 7 "nodiscard")
endif()
emb_http_http_refusal(emb_http_refuses_discarded_header_set 8 "nodiscard")
emb_http_http_refusal(emb_http_refuses_discarded_set_body 9 "nodiscard")

# The fixed parser corpus runs in CI. libFuzzer explores generated input for
# the parser and service.
house_cxx_add_fuzzer(emb_http_parser_fuzz
    PACKAGE emb_http
    SOURCE http_parser_fuzz.cpp
    LIBRARIES emb_http::http
)
house_cxx_add_fuzzer(emb_http_service_fuzz
    PACKAGE emb_http
    SOURCE http_service_fuzz.cpp
    LIBRARIES emb_http::http emb_http::testing
)

# An HttpResponse is several KiB, and the receive callback can run on a
# 2 KiB stack. GCC reports every frame of the service, so the check holds
# whatever is inlined into what (AR-13).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_library(emb_http_http_stack_probe OBJECT
        ${PROJECT_SOURCE_DIR}/src/http/http_service.cpp)
    # Compile the service source as the library does, with its private
    # include paths and definitions.
    target_link_libraries(emb_http_http_stack_probe PRIVATE
        emb_http_strict emb_http::http)
    target_include_directories(emb_http_http_stack_probe PRIVATE
        $<TARGET_PROPERTY:emb_http_http,INCLUDE_DIRECTORIES>)
    target_compile_definitions(emb_http_http_stack_probe PRIVATE
        $<TARGET_PROPERTY:emb_http_http,COMPILE_DEFINITIONS>)
    # Sanitiser instrumentation enlarges every frame, so the bound applies to
    # uninstrumented host frames. The object is never linked, so no runtime is
    # missing.
    target_compile_options(emb_http_http_stack_probe PRIVATE
        -fstack-usage -fno-sanitize=all)
    # One compile command per source keeps clang-tidy to the library's own.
    set_target_properties(emb_http_http_stack_probe PROPERTIES
        EXPORT_COMPILE_COMMANDS OFF)
    add_test(NAME emb_http.StackUsage.BoundaryResponsesBuildNoHttpResponse
        COMMAND ${CMAKE_COMMAND}
            -DOBJECT=$<TARGET_OBJECTS:emb_http_http_stack_probe>
            -DLIMIT=1024
            -P ${CMAKE_CURRENT_SOURCE_DIR}/check_stack_usage.cmake)
endif()
