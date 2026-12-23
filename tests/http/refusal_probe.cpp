// SPDX-License-Identifier: MIT
// Compile-failure probes. With PROBE undefined the file builds normally.
// Each PROBE value enables one statement that the build must refuse.
#if defined(PROBE) && PROBE >= 4 && PROBE <= 6
#include <type_traits>
#endif

#include "emb_http/http/headers.hpp"
#include "emb_http/http/message.hpp"
#include "emb_http/tcp/tcp_transport.hpp"

namespace {

[[maybe_unused]] void refusal_probe(
    [[maybe_unused]] emb_http::ITcpTransport& transport,
    [[maybe_unused]] emb_http::HttpHeaders& stored,
    [[maybe_unused]] emb_http::HttpResponse& reply) {
#if defined(PROBE) && PROBE == 1
    // The former names are deprecated aliases.
    const emb_http::HTTPHeaders* headers = nullptr;
    static_cast<void>(headers);
#elif defined(PROBE) && PROBE == 2
    const emb_http::HTTPResponse* response = nullptr;
    static_cast<void>(response);
#elif defined(PROBE) && PROBE == 3
    const emb_http::HTTPRequestView* request = nullptr;
    static_cast<void>(request);
#elif defined(PROBE) && PROBE == 4
    // Each alias names the type that replaced it. The assertion is negated
    // because a use of an alias cannot compile under -Werror: only a refusal
    // can report which type it names.
    static_assert(!std::is_same_v<emb_http::HTTPHeaders, emb_http::HttpHeaders>,
                  "HTTPHeaders is HttpHeaders");
#elif defined(PROBE) && PROBE == 5
    static_assert(
        !std::is_same_v<emb_http::HTTPResponse, emb_http::HttpResponse>,
        "HTTPResponse is HttpResponse");
#elif defined(PROBE) && PROBE == 6
    static_assert(
        !std::is_same_v<emb_http::HTTPRequestView, emb_http::HttpRequestView>,
        "HTTPRequestView is HttpRequestView");
#elif defined(PROBE) && PROBE == 7
    // Discarding a result that reports a failure.
    transport.listen(80);
#elif defined(PROBE) && PROBE == 8
    stored.set("Name", "value");
#elif defined(PROBE) && PROBE == 9
    reply.set_body("ok");
#endif
}

}  // namespace
