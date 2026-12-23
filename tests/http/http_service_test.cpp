// SPDX-License-Identifier: MIT
// HttpService over the fake transport: routing, responses, timeouts, limits
// and counters (AR-17, AR-18, NR-9, OR-1, RR-4).
#include "emb_http/http/http_service.hpp"

#include <algorithm>
#include <array>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "emb_http/config/sizing.hpp"
#include "emb_http/http/message.hpp"
#include "emb_http/tcp/tcp_transport.hpp"
#include "emb_http/testing/fake_tcp_transport.hpp"
#include "emb_http/testing/service_harness.hpp"
#include "emb_util/heap/heap_watermark.hpp"
#include "emb_util/testing/allocation_counter.hpp"

using emb_http::Disposition;
using emb_http::HttpRequestView;
using emb_http::HttpResponse;
using emb_http::HttpService;
using emb_http::StaticBody;
using emb_http::testing::FakeTcpTransport;
using Harness = emb_http::testing::ServiceHarness;
using ConnectionId = emb_http::ITcpTransport::ConnectionId;

namespace {

constexpr std::string_view GET_ROOT = "GET / HTTP/1.1\r\nHost: h\r\n\r\n";
constexpr std::string_view GET_ID = "GET /id HTTP/1.1\r\nHost: h\r\n\r\n";
constexpr std::string_view GET_DEFERRED =
    "GET /defer HTTP/1.1\r\nHost: h\r\n\r\n";
constexpr std::string_view FIRST_BYTE = "G";
constexpr std::string_view PARTIAL_UPLOAD =
    "POST /u HTTP/1.1\r\nHost: h\r\nContent-Length: 10\r\n\r\nab";
constexpr std::string_view GET_BIG = "GET /big HTTP/1.1\r\nHost: h\r\n\r\n";
constexpr std::string_view GET_BIG_AND_MORE =
    "GET /big HTTP/1.1\r\nHost: h\r\n\r\nGET /bi";
constexpr std::string_view ECHO_HEAD_1_0 =
    "POST /echo HTTP/1.0\r\nHost: h\r\nContent-Length: 5\r\nExpect: "
    "100-continue\r\n\r\n";
constexpr std::string_view GET_PAD = "GET /pad HTTP/1.1\r\nHost: h\r\n\r\n";
constexpr std::string_view ECHO_HEAD =
    "POST /echo HTTP/1.1\r\nHost: h\r\nContent-Length: 5\r\nExpect: "
    "100-continue\r\n\r\n";
constexpr std::string_view ECHO_BODY = "hello";
constexpr std::string_view GET_DIRECT =
    "GET /direct HTTP/1.1\r\nHost: h\r\n\r\n";
constexpr std::string_view GET_BODY = "GET /body HTTP/1.1\r\nHost: h\r\n\r\n";
constexpr std::string_view GET_ROOT_CLOSE =
    "GET / HTTP/1.1\r\nHost: h\r\nConnection: close\r\n\r\n";

std::string round_trip(Harness& harness, ConnectionId id,
                       std::string_view request) {
    return harness.round_trip(id, request);
}

}  // namespace

TEST(HttpServiceTest, RoutesGetRequestToHandler) {
    Harness harness;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/hello", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_EQ(res.set_body("hi there"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n");

    EXPECT_TRUE(response.starts_with("HTTP/1.1 200 OK\r\n"));
    EXPECT_NE(response.find("Content-Length: 8\r\n"), std::string::npos);
    EXPECT_TRUE(response.ends_with("hi there"));
}

TEST(HttpServiceTest, UnknownRouteReturns404) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET /nope HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 404 Not Found\r\n"));
}

// A URI registered under another method returns 405 (NR-8).
TEST(HttpServiceTest, KnownUriWrongMethodReturns405WithAllow) {
    Harness harness;
    auto ok = [](const HttpRequestView&, HttpResponse& res) {
        EXPECT_EQ(res.set_body("ok"), HttpResponse::BodyResult::SET);
        return Disposition::COMPLETE;
    };
    EXPECT_TRUE(harness.service->add_route("GET", "/thing", ok));
    EXPECT_TRUE(harness.service->add_route("PUT", "/thing", ok));
    const ConnectionId id = harness.wire->connect();
    // Allow lists GET and PUT for the unregistered DELETE method (RFC 9110
    // §15.5.6).
    const std::string response =
        round_trip(harness, id, "DELETE /thing HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 405 Method Not Allowed\r\n"));
    const std::size_t allow = response.find("Allow: ");
    ASSERT_NE(allow, std::string::npos);
    const std::string allow_line =
        response.substr(allow, response.find("\r\n", allow) - allow);
    EXPECT_NE(allow_line.find("GET"), std::string::npos);
    EXPECT_NE(allow_line.find("PUT"), std::string::npos);
}

// Wildcard routes contribute to Allow (NR-8).
TEST(HttpServiceTest, WildcardRouteContributesToAllowOn405) {
    Harness harness;
    EXPECT_TRUE(harness.service->add_route(
        "POST", "/files/*", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_EQ(res.set_body("ok"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET /files/a.txt HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 405 Method Not Allowed\r\n"));
    EXPECT_NE(response.find("Allow: POST\r\n"), std::string::npos);
}

TEST(HttpServiceTest, AllowListsEveryMethodWithoutTruncation) {
    Harness harness;
    // Every method token must fit in full at the maximum count and length.
    constexpr int METHOD_COUNT = 8;
    std::vector<std::string> methods;
    methods.reserve(METHOD_COUNT);
    for (int i = 0; i < METHOD_COUNT; ++i) {
        methods.push_back("CUSTOMMETHODM0" + std::to_string(i));
    }
    for (const std::string& method : methods) {
        EXPECT_TRUE(harness.service->add_route(
            method, "/x", [](const HttpRequestView&, HttpResponse& res) {
                EXPECT_EQ(res.set_body("ok"), HttpResponse::BodyResult::SET);
                return Disposition::COMPLETE;
            }));
    }
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET /x HTTP/1.1\r\nHost: h\r\n\r\n");
    ASSERT_TRUE(response.starts_with("HTTP/1.1 405 Method Not Allowed\r\n"));
    for (const std::string& method : methods) {
        EXPECT_NE(response.find(method), std::string::npos)
            << "missing " << method;
    }
}

// HEAD support follows GET support (RFC 9110 §9.1).

TEST(HttpServiceTest, HeadIsServedFromGetRouteWithoutBody) {
    Harness harness;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/page", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_EQ(res.set_body("page body"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "HEAD /page HTTP/1.1\r\nHost: h\r\n\r\n");

    // The Content-Length describes GET's body despite HEAD sending no body
    // bytes.
    EXPECT_TRUE(response.starts_with("HTTP/1.1 200 OK\r\n"));
    EXPECT_NE(response.find("Content-Length: 9\r\n"), std::string::npos);
    EXPECT_TRUE(response.ends_with("\r\n\r\n"));
    ASSERT_TRUE(
        // Incorrect HEAD framing would corrupt the next response.
        harness.wire->is_open(id));

    const std::string all =
        round_trip(harness, id, "GET /page HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_TRUE(all.ends_with("page body"));
}

TEST(HttpServiceTest, ExplicitHeadRouteWinsOverGetFallback) {
    Harness harness;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/r", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_EQ(res.set_body("get"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    EXPECT_TRUE(harness.service->add_route(
        "HEAD", "/r", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.headers.set("X-Head", "1"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "HEAD /r HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_NE(response.find("X-Head: 1\r\n"), std::string::npos);
    EXPECT_TRUE(response.ends_with("\r\n\r\n"));
}

TEST(HttpServiceTest, HeadOnChunkedRouteEmitsHeadersOnlyNoLastChunk) {
    Harness harness;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/stream", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.set_body_generator(
                [](void*, std::size_t, std::span<std::uint8_t>) {
                    return std::size_t{0};
                },
                nullptr, "text/plain"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "HEAD /stream HTTP/1.1\r\nHost: h\r\n\r\n");
    // HEAD sends neither chunks nor a last-chunk (RFC 9110 §9.3.2).
    EXPECT_NE(response.find("Transfer-Encoding: chunked\r\n"),
              std::string::npos);
    EXPECT_TRUE(response.ends_with("\r\n\r\n"));
    EXPECT_FALSE(response.ends_with("0\r\n\r\n"));
    EXPECT_TRUE(harness.wire->is_open(id));
}

TEST(HttpServiceTest, HeadOnUnroutedUriIs404WithoutBody) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "HEAD /missing HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 404 Not Found\r\n"));
    EXPECT_TRUE(response.ends_with("\r\n\r\n"));
}

TEST(HttpServiceTest, PostBodyIsReadableByHandler) {
    Harness harness;
    std::string got_body;
    EXPECT_TRUE(harness.service->add_route(
        "POST", "/echo", [&](const HttpRequestView& req, HttpResponse& res) {
            got_body.assign(req.body.begin(), req.body.end());
            EXPECT_EQ(res.set_body("ok"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    round_trip(
        harness, id,
        "POST /echo HTTP/1.1\r\nHost: h\r\nContent-Length: 5\r\n\r\nhello");
    EXPECT_EQ(got_body, "hello");
}

TEST(HttpServiceTest, KeepAliveByDefaultOnHttp11) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET / HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_NE(response.find("Connection: keep-alive\r\n"), std::string::npos);
    EXPECT_TRUE(harness.wire->is_open(id));
}

TEST(HttpServiceTest, ConnectionCloseHeaderClosesSocket) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    const std::string response = round_trip(
        harness, id, "GET / HTTP/1.1\r\nHost: h\r\nConnection: close\r\n\r\n");
    EXPECT_NE(response.find("Connection: close\r\n"), std::string::npos);
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().disconnect_server_closed, 1U);
}

TEST(HttpServiceTest, Http10DefaultsToClose) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET / HTTP/1.0\r\n\r\n");
    EXPECT_NE(response.find("Connection: close\r\n"), std::string::npos);
    EXPECT_FALSE(harness.wire->is_open(id));
}

TEST(HttpServiceTest, KeepAliveRequestCapClosesOnLastAllowed) {
    Harness harness;
    HttpService::KeepAliveConfig cfg;
    cfg.max_requests_per_connection = 2;
    harness.service->set_keep_alive_config(cfg);
    const ConnectionId id = harness.wire->connect();

    EXPECT_EQ(harness.wire->deliver_text(id, GET_ROOT), GET_ROOT.size());
    harness.flush(id);
    EXPECT_TRUE(harness.wire->is_open(id));

    EXPECT_EQ(harness.wire->deliver_text(id, GET_ROOT), GET_ROOT.size());
    harness.flush(id);
    EXPECT_FALSE(harness.wire->is_open(id));
}

TEST(HttpServiceTest, PipelinedRequestsAnsweredInOrder) {
    Harness harness;
    int n = 0;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/a", [&](const HttpRequestView&, HttpResponse& res) {
            EXPECT_EQ(res.set_body(std::to_string(++n)),
                      HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response = round_trip(
        harness, id,
        "GET /a HTTP/1.1\r\nHost: h\r\n\r\nGET /a HTTP/1.1\r\nHost: h\r\n\r\n");
    const std::size_t first = response.find("HTTP/1.1 200");
    ASSERT_NE(first, std::string::npos);
    const std::size_t second = response.find("HTTP/1.1 200", first + 1);
    ASSERT_NE(second, std::string::npos);
    EXPECT_EQ(response.find("HTTP/1.1 200", second + 1), std::string::npos)
        << "two pipelined requests must produce exactly two responses";
    EXPECT_EQ(n, 2) << "the handler must run once per pipelined request";
    EXPECT_TRUE(response.ends_with("2"));
}

// The outliving X body supports sizes larger than a copied body may hold
// (BR-14).
namespace {
std::string_view x_body(std::size_t size) {
    static const std::string BODY(200000, 'X');
    return std::string_view(BODY).substr(0, size);
}
}  // namespace

// Streaming across backpressure (AR-5).

TEST(HttpServiceTest, LargeResponseStreamsWithoutTruncationUnderBackpressure) {
    Harness harness(
        /*send_capacity=*/512);  // The small buffer forces resumption.
    constexpr std::size_t BODY = 200000;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/big", [&](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.set_body_static(
                StaticBody::outliving_response(x_body(BODY))));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET /big HTTP/1.1\r\nHost: h\r\n\r\n");

    EXPECT_TRUE(response.starts_with("HTTP/1.1 200 OK\r\n"));
    EXPECT_NE(response.find("Content-Length: 200000\r\n"), std::string::npos);
    const std::size_t body_start = response.find("\r\n\r\n") + 4;
    EXPECT_EQ(response.size() - body_start, BODY);
    EXPECT_GT(harness.service->statistics().backpressure_events, 0U);
}

// Boundary cases (BR-1..BR-8).

TEST(HttpServiceTest, OversizedContentLengthReturns413) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    const std::string response = round_trip(
        harness, id,
        "POST / HTTP/1.1\r\nHost: h\r\nContent-Length: 100000\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 413"));
    EXPECT_NE(response.find("Connection: close\r\n"), std::string::npos);
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().parse_errors, 1U);
}

TEST(HttpServiceTest, OverlongUriReturns414) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    const std::string uri(600, 'a');
    const std::string response =
        round_trip(harness, id, "GET /" + uri + " HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 414"));
}

TEST(HttpServiceTest, TooManyHeadersReturns431) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    std::string request = "GET / HTTP/1.1\r\nHost: h\r\n";
    for (int i = 0; i < 20; ++i) {
        request += "H" + std::to_string(i) + ": v\r\n";
    }
    request += "\r\n";
    const std::string response = round_trip(harness, id, request);
    EXPECT_TRUE(response.starts_with("HTTP/1.1 431"));
}

TEST(HttpServiceTest, ChunkedRequestBodyIsDecodedForHandler) {
    Harness harness;
    std::string got;
    EXPECT_TRUE(harness.service->add_route(
        "POST", "/upload", [&](const HttpRequestView& req, HttpResponse& res) {
            got.assign(req.body.begin(), req.body.end());
            EXPECT_EQ(res.set_body("ok"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response = round_trip(
        harness, id,
        "POST /upload HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n"
        "5\r\nhello\r\n2\r\n!!\r\n0\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 200"));
    EXPECT_EQ(got, "hello!!");
}

TEST(HttpServiceTest, UnsupportedTransferEncodingReturns501) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    const std::string response = round_trip(
        harness, id,
        "POST / HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: gzip\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 501"));
}

TEST(HttpServiceTest, MalformedRequestLineReturns400) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    const std::string response = round_trip(harness, id, "GET /x\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 400"));
}

// An HTTP/1.1 request must carry exactly one Host field (NR-7).
TEST(HttpServiceTest, Http11WithoutHostReturns400) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET / HTTP/1.1\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 400 Bad Request\r\n"));
}

// The boundary response is the same bytes whichever way it is built (AR-13,
// BR-8, BR-11).
TEST(HttpServiceTest, ABoundaryResponseHasAFixedHeadAndTheReasonAsBody) {
    Harness harness;
    const ConnectionId bad = harness.wire->connect();
    EXPECT_EQ(round_trip(harness, bad, "GET /x\r\n\r\n"),
              "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain\r\n"
              "Content-Length: 11\r\nConnection: close\r\nServer: emb-http\r\n"
              "\r\nBad Request");

    const ConnectionId version = harness.wire->connect();
    EXPECT_EQ(round_trip(harness, version, "GET /x HTTP/2.0\r\n\r\n"),
              "HTTP/1.1 505 HTTP Version Not Supported\r\n"
              "Content-Type: text/plain\r\nContent-Length: 26\r\n"
              "Connection: close\r\nServer: emb-http\r\n\r\n"
              "HTTP Version Not Supported");
}

TEST(HttpServiceTest, UnsupportedHttpVersionReturns505) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    // A syntactically valid unsupported version returns 505 (RFC 9110
    // §15.6.6).
    const std::string response =
        round_trip(harness, id, "GET /x HTTP/2.0\r\n\r\n");
    EXPECT_TRUE(
        response.starts_with("HTTP/1.1 505 HTTP Version Not Supported"));
}

// Service teardown accounting (AR-4).

// Timeouts contribute to their reason count and total. FIN counts as
// peer_closed (OR-1).
TEST(HttpServiceTest, PeerCloseAndTheTimeoutTotalAreCounted) {
    Harness harness;
    const ConnectionId closed = harness.wire->connect();
    harness.wire->close_peer(closed);
    EXPECT_EQ(harness.service->statistics().disconnect_peer_closed, 1U);

    const ConnectionId stalled = harness.wire->connect();
    EXPECT_EQ(harness.wire->deliver_text(stalled, FIRST_BYTE),
              FIRST_BYTE.size());
    harness.wire->advance_time(6000);
    ASSERT_FALSE(harness.wire->is_open(stalled));
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_header, 1U);
    EXPECT_EQ(harness.service->statistics().disconnect_timeout, 1U);
    EXPECT_EQ(harness.service->statistics().disconnect_peer_closed, 1U);
}

// Local aborts have a separate count from peer resets (OR-1).
TEST(HttpServiceTest, LocalAbortIsCountedApartFromAPeerReset) {
    Harness harness;
    const ConnectionId aborted = harness.wire->connect();
    harness.wire->abort_local(aborted);
    EXPECT_FALSE(harness.wire->is_open(aborted));
    EXPECT_EQ(harness.service->statistics().disconnect_aborted, 1U);
    EXPECT_EQ(harness.service->statistics().disconnect_peer_reset, 0U);

    const ConnectionId reset = harness.wire->connect();
    harness.wire->reset_peer(reset);
    EXPECT_EQ(harness.service->statistics().disconnect_aborted, 1U);
    EXPECT_EQ(harness.service->statistics().disconnect_peer_reset, 1U);
}

TEST(HttpServiceTest, PeerResetFreesSlotAndCountsReason) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    harness.wire->reset_peer(id);
    EXPECT_EQ(harness.service->statistics().disconnect_peer_reset, 1U);

    for (std::size_t i = 0; i < FakeTcpTransport::MAX_CLIENTS; ++i) {
        EXPECT_TRUE(harness.wire->connect().valid());
    }
}

TEST(HttpServiceTest, ConcurrentConnectionsAreIsolated) {
    Harness harness;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/id", [](const HttpRequestView& req, HttpResponse& res) {
            EXPECT_EQ(res.set_body(std::string(req.uri)),
                      HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId first = harness.wire->connect();
    const ConnectionId second = harness.wire->connect();

    EXPECT_EQ(harness.wire->deliver_text(first, GET_ID), GET_ID.size());
    EXPECT_EQ(harness.wire->deliver_text(second, GET_ID), GET_ID.size());
    harness.flush(first);
    harness.flush(second);

    EXPECT_TRUE(harness.wire->sent_text(first).ends_with("/id"));
    EXPECT_TRUE(harness.wire->sent_text(second).ends_with("/id"));
    EXPECT_EQ(harness.service->statistics().requests_completed, 2U);
}

TEST(HttpServiceTest, StatisticsTrackAcceptsAndRequests) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    round_trip(harness, id, "GET / HTTP/1.1\r\nHost: h\r\n\r\n");
    const auto& stats = harness.service->statistics();
    EXPECT_EQ(stats.accepts, 1U);
    EXPECT_EQ(stats.requests_completed, 1U);
    EXPECT_EQ(stats.slot_high_watermark, 1U);
    EXPECT_GT(stats.bytes_out, 0U);
    EXPECT_GT(stats.bytes_in, 0U);
}

// Static and generated response bodies (AR-2, AR-5).

TEST(HttpServiceTest, StaticBodyIsServed) {
    Harness harness;
    static constexpr std::string_view PAGE = "static flash page";
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/static", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.set_body_static(
                StaticBody::outliving_response(PAGE), "text/plain"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET /static HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 200 OK\r\n"));
    EXPECT_NE(response.find("Content-Length: 17\r\n"), std::string::npos);
    EXPECT_TRUE(response.ends_with(PAGE));
}

// The byte-offset pattern catches incorrect resumption.
namespace {
std::size_t pattern_generator(void* /*ctx*/, std::size_t offset,
                              std::span<std::uint8_t> out) {
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<std::uint8_t>((offset + i) % 251U);
    }
    return out.size();
}
}  // namespace

TEST(HttpServiceTest, GeneratorBodyStreamsLargeBodyBitExactUnderBackpressure) {
    Harness harness(/*send_capacity=*/512);
    // The body is 256 KiB.
    constexpr std::size_t BODY = std::size_t{256} * 1024;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/gen", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.set_body_generator(pattern_generator, nullptr, BODY,
                                               "application/octet-stream"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    std::string response =
        round_trip(harness, id, "GET /gen HTTP/1.1\r\nHost: h\r\n\r\n");

    EXPECT_NE(response.find("Content-Length: 262144\r\n"), std::string::npos);
    const std::size_t body_start = response.find("\r\n\r\n") + 4;
    ASSERT_EQ(response.size() - body_start, BODY);
    for (std::size_t i = 0; i < BODY; ++i) {
        ASSERT_EQ(static_cast<std::uint8_t>(response[body_start + i]),
                  static_cast<std::uint8_t>(i % 251U))
            << "mismatch at body offset " << i;
    }
    EXPECT_GT(harness.service->statistics().backpressure_events, 0U);
}

// The produced-byte count detects regeneration of discarded chunks.
struct CountingGenerator {
    std::size_t bytes_produced = 0;
    std::size_t calls = 0;
};

namespace {
std::size_t counting_generator(void* ctx, std::size_t offset,
                               std::span<std::uint8_t> out) {
    auto* state = static_cast<CountingGenerator*>(ctx);
    ++state->calls;
    state->bytes_produced += out.size();
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<std::uint8_t>((offset + i) % 251U);
    }
    return out.size();
}
}  // namespace

TEST(HttpServiceTest, GeneratorIsNotReinvokedForBytesTheRingRejects) {
    Harness harness(
        /*send_capacity=*/512);  // The small ring forces repeated stalls.
    constexpr std::size_t BODY = std::size_t{16} * 1024;
    CountingGenerator gen;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/gen", [&](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.set_body_generator(counting_generator, &gen, BODY,
                                               "application/octet-stream"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET /gen HTTP/1.1\r\nHost: h\r\n\r\n");

    const std::size_t body_start = response.find("\r\n\r\n") + 4;
    ASSERT_EQ(response.size() - body_start, BODY);
    EXPECT_EQ(gen.bytes_produced, BODY);
    EXPECT_GT(harness.service->statistics().backpressure_events, 0U);
}

// Unknown-length response bodies (NR-6).

// The produced-byte count detects duplicate generation across stalls.
struct BoundedGenerator {
    std::size_t total = 0;
    std::size_t produced = 0;
};

namespace {
std::size_t bounded_generator(void* ctx, std::size_t offset,
                              std::span<std::uint8_t> out) {
    auto* state = static_cast<BoundedGenerator*>(ctx);
    if (offset >= state->total) {
        return 0;
    }
    const std::size_t n = std::min(out.size(), state->total - offset);
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = static_cast<std::uint8_t>((offset + i) % 251U);
    }
    state->produced += n;
    return n;
}
}  // namespace

namespace {
std::string decode_chunked(std::string_view framed) {
    std::string out;
    std::size_t pos = 0;
    while (pos < framed.size()) {
        const std::size_t eol = framed.find("\r\n", pos);
        if (eol == std::string_view::npos) {
            break;
        }
        const std::size_t size =
            std::stoul(std::string(framed.substr(pos, eol - pos)), nullptr, 16);
        pos = eol + 2;
        if (size == 0) {
            break;
        }
        out.append(framed.substr(pos, size));
        pos += size + 2;
    }
    return out;
}
}  // namespace

namespace {
void expect_pattern(std::string_view body) {
    for (std::size_t i = 0; i < body.size(); ++i) {
        ASSERT_EQ(static_cast<std::uint8_t>(body[i]),
                  static_cast<std::uint8_t>(i % 251U))
            << "mismatch at body offset " << i;
    }
}
}  // namespace

TEST(HttpServiceTest, ChunkedGeneratorResponseRoundTrips) {
    Harness harness;
    BoundedGenerator gen{.total = 3000U};
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/stream", [&](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(
                res.set_body_generator(bounded_generator, &gen, "text/plain"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string resp =
        round_trip(harness, id, "GET /stream HTTP/1.1\r\nHost: h\r\n\r\n");

    EXPECT_NE(resp.find("Transfer-Encoding: chunked\r\n"), std::string::npos);
    EXPECT_EQ(resp.find("Content-Length:"), std::string::npos);
    EXPECT_TRUE(resp.ends_with("0\r\n\r\n"));  // last-chunk terminator

    const std::size_t body_start = resp.find("\r\n\r\n") + 4;
    const std::string decoded =
        decode_chunked(std::string_view(resp).substr(body_start));
    ASSERT_EQ(decoded.size(), gen.total);
    expect_pattern(decoded);
}

TEST(HttpServiceTest, ChunkedResponseStreamsBitExactUnderBackpressure) {
    Harness harness(
        // The small ring splits framing across resumptions.
        /*send_capacity=*/64);
    BoundedGenerator gen{.total = 8192U};
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/stream", [&](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(
                res.set_body_generator(bounded_generator, &gen, "text/plain"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string resp =
        round_trip(harness, id, "GET /stream HTTP/1.1\r\nHost: h\r\n\r\n");

    const std::size_t body_start = resp.find("\r\n\r\n") + 4;
    const std::string decoded =
        decode_chunked(std::string_view(resp).substr(body_start));
    ASSERT_EQ(decoded.size(), gen.total);
    expect_pattern(decoded);
    EXPECT_EQ(gen.produced, gen.total);
    EXPECT_GT(harness.service->statistics().backpressure_events, 0U);
}

TEST(HttpServiceTest, ChunkedDowngradesToCloseDelimitedForHttp10) {
    Harness harness;
    BoundedGenerator gen{.total = 1000U};
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/stream", [&](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(
                res.set_body_generator(bounded_generator, &gen, "text/plain"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string resp =
        round_trip(harness, id, "GET /stream HTTP/1.0\r\n\r\n");

    EXPECT_EQ(resp.find("Transfer-Encoding"), std::string::npos);
    EXPECT_EQ(resp.find("Content-Length"), std::string::npos);
    EXPECT_NE(resp.find("Connection: close\r\n"), std::string::npos);
    const std::size_t body_start = resp.find("\r\n\r\n") + 4;
    ASSERT_EQ(resp.size() - body_start, gen.total);
    expect_pattern(std::string_view(resp).substr(body_start));
    EXPECT_FALSE(
        // EOF is the only body delimiter for this response.
        harness.wire->is_open(id));
}

TEST(HttpServiceTest, Http10DowngradeOverridesAHandlerSetKeepAliveHeader) {
    // A close-delimited body must not announce keep-alive, which would hide
    // its end from the client (NR-2, NR-6).
    Harness harness;
    BoundedGenerator gen{.total = 300U};
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/stream", [&](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.headers.set("Connection", "keep-alive"));
            EXPECT_TRUE(res.headers.set("Keep-Alive", "timeout=15"));
            EXPECT_TRUE(
                res.set_body_generator(bounded_generator, &gen, "text/plain"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string resp =
        round_trip(harness, id, "GET /stream HTTP/1.0\r\n\r\n");

    EXPECT_NE(resp.find("Connection: close\r\n"), std::string::npos);
    EXPECT_EQ(resp.find("keep-alive"), std::string::npos);
    EXPECT_EQ(resp.find("Keep-Alive"), std::string::npos);
    EXPECT_EQ(resp.find("Transfer-Encoding"), std::string::npos);
    EXPECT_EQ(resp.find("Content-Length"), std::string::npos);
    const std::size_t body_start = resp.find("\r\n\r\n") + 4;
    ASSERT_EQ(resp.size() - body_start, gen.total);
    EXPECT_FALSE(harness.wire->is_open(id));
}

TEST(HttpServiceTest, RequestCapClosesDespiteAHandlerSetKeepAliveHeader) {
    // A handler cannot override the request cap with Connection: keep-alive.
    Harness harness;
    HttpService::KeepAliveConfig config;
    config.max_requests_per_connection = 1;
    harness.service->set_keep_alive_config(config);
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/ping", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.headers.set("Connection", "keep-alive"));
            EXPECT_EQ(res.set_body("pong"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string resp =
        round_trip(harness, id, "GET /ping HTTP/1.1\r\nHost: h\r\n\r\n");

    EXPECT_NE(resp.find("Connection: close\r\n"), std::string::npos);
    EXPECT_EQ(resp.find("keep-alive"), std::string::npos);
    EXPECT_FALSE(harness.wire->is_open(id));
}

TEST(HttpServiceTest, KeepAliveSurvivesChunkedResponse) {
    Harness harness;
    BoundedGenerator gen{.total = 500U};
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/stream", [&](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(
                res.set_body_generator(bounded_generator, &gen, "text/plain"));
            return Disposition::COMPLETE;
        }));
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/ping", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_EQ(res.set_body("pong"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();

    const std::string r1 =
        round_trip(harness, id, "GET /stream HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_NE(r1.find("Transfer-Encoding: chunked\r\n"), std::string::npos);
    ASSERT_TRUE(
        // The last-chunk delimits the body without closing TCP.
        harness.wire->is_open(id));

    const std::string all =
        round_trip(harness, id, "GET /ping HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_TRUE(all.ends_with("pong"));
}

// Counter accounting (OR-1).

TEST(HttpServiceTest, TheCountersAccountForEveryConnection) {
    // A small send window, so a large response stalls for the write timeout.
    Harness harness(/*send_capacity=*/512);
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/big", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.set_body_static(
                StaticBody::outliving_response(x_body(100000))));
            return Disposition::COMPLETE;
        }));
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/defer", [](const HttpRequestView&, HttpResponse&) {
            return Disposition::PENDING;
        }));
    const auto closed = [&] {
        const auto& stats = harness.service->statistics();
        return stats.disconnect_peer_closed + stats.disconnect_peer_reset +
               stats.disconnect_aborted + stats.disconnect_timeout +
               stats.disconnect_server_closed;
    };
    // Each close path and timeout kind has its own connection.
    harness.wire->close_peer(harness.wire->connect());
    harness.wire->reset_peer(harness.wire->connect());
    harness.wire->abort_local(harness.wire->connect());
    // The server closes this connection.
    round_trip(harness, harness.wire->connect(), "BAD\r\n\r\n");
    // This connection idles.
    round_trip(harness, harness.wire->connect(),
               "GET / HTTP/1.1\r\nHost: h\r\n\r\n");
    // This connection reaches the header deadline.
    EXPECT_EQ(harness.wire->deliver_text(harness.wire->connect(), FIRST_BYTE),
              FIRST_BYTE.size());
    // This connection reaches the body deadline.
    EXPECT_EQ(
        harness.wire->deliver_text(harness.wire->connect(), PARTIAL_UPLOAD),
        PARTIAL_UPLOAD.size());
    // This connection's unacknowledged response holds a write deadline.
    EXPECT_EQ(harness.wire->deliver_text(harness.wire->connect(), GET_BIG),
              GET_BIG.size());
    // This connection reaches the drain linger deadline.
    EXPECT_EQ(
        harness.wire->deliver_text(harness.wire->connect(), GET_ROOT_CLOSE),
        GET_ROOT_CLOSE.size());
    // The pending handler retains its own deadline.
    EXPECT_EQ(harness.wire->deliver_text(harness.wire->connect(), GET_DEFERRED),
              GET_DEFERRED.size());
    // Sixteen seconds exceeds every deadline, including idle.
    harness.wire->advance_time(16000);

    const auto& stats = harness.service->statistics();
    EXPECT_EQ(stats.accepts, 10U);
    EXPECT_EQ(harness.service->active_connections(), 0U);
    EXPECT_EQ(stats.accepts, closed() + harness.service->active_connections());
    for (const std::uint32_t kind :
         {stats.disconnect_peer_closed, stats.disconnect_peer_reset,
          stats.disconnect_aborted, stats.disconnect_timeout_header,
          stats.disconnect_timeout_body, stats.disconnect_timeout_idle,
          stats.disconnect_timeout_write, stats.disconnect_timeout_drain,
          stats.disconnect_timeout_handler}) {
        EXPECT_EQ(kind, 1U);
    }
    EXPECT_EQ(stats.disconnect_server_closed, 1U);
    EXPECT_EQ(
        stats.disconnect_timeout,
        stats.disconnect_timeout_header + stats.disconnect_timeout_body +
            stats.disconnect_timeout_idle + stats.disconnect_timeout_write +
            stats.disconnect_timeout_drain + stats.disconnect_timeout_handler);
    EXPECT_EQ(stats.parse_errors,
              stats.parse_errors_400 + stats.parse_errors_413 +
                  stats.parse_errors_414 + stats.parse_errors_417 +
                  stats.parse_errors_431 + stats.parse_errors_501 +
                  stats.parse_errors_505);
    EXPECT_EQ(stats.parse_errors, 1U);
}

TEST(HttpServiceTest, RefusalsCounterIncrementsWhenSlotsFull) {
    Harness harness;
    std::vector<ConnectionId> ids;
    for (std::size_t i = 0; i < FakeTcpTransport::MAX_CLIENTS; ++i) {
        const ConnectionId id = harness.wire->connect();
        EXPECT_TRUE(id.valid());
        ids.push_back(id);
    }
    // Slot exhaustion rejects the connection at TCP level (BR-6).
    EXPECT_FALSE(harness.wire->connect().valid());
    EXPECT_EQ(harness.service->statistics().refusals_slot_full, 1U);
}

TEST(HttpServiceTest, ParseErrorClassCountersAreTracked) {
    Harness harness;
    auto send = [&](std::string_view req) {
        const ConnectionId id = harness.wire->connect();
        round_trip(harness, id, req);
    };
    // One request each for the 413, 414, 431, 501, 400 and 505 classes;
    // UnknownExpectationReturns417 covers 417.
    send("POST / HTTP/1.1\r\nHost: h\r\nContent-Length: 100000\r\n\r\n");
    send("GET /" + std::string(600, 'a') + " HTTP/1.1\r\nHost: h\r\n\r\n");
    {
        std::string req = "GET / HTTP/1.1\r\nHost: h\r\n";
        for (int i = 0; i < 20; ++i) {
            req += "H" + std::to_string(i) + ": v\r\n";
        }
        req += "\r\n";
        send(req);
    }
    send("POST / HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: gzip\r\n\r\n");
    send("GET /x\r\n\r\n");
    send("GET /x HTTP/2.0\r\n\r\n");

    const auto& text = harness.service->statistics();
    EXPECT_EQ(text.parse_errors_413, 1U);
    EXPECT_EQ(text.parse_errors_414, 1U);
    EXPECT_EQ(text.parse_errors_431, 1U);
    EXPECT_EQ(text.parse_errors_501, 1U);
    EXPECT_EQ(text.parse_errors_400, 1U);
    EXPECT_EQ(text.parse_errors_505, 1U);
    EXPECT_EQ(text.parse_errors, 6U);
}

// Transport timeout scans (TR-1..TR-5).

TEST(HttpServiceTest, HeaderTimeoutClosesSlowlorisAndCountsIt) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    // Drip-fed bytes must not reset the header window from accept.
    for (int i = 0; i < 4; ++i) {
        // The header window closes the connection before the last byte, which
        // the fake then refuses.
        EXPECT_EQ(harness.wire->deliver_text(id, FIRST_BYTE),
                  i < 3 ? FIRST_BYTE.size() : 0U);
        harness.wire->advance_time(2000);
    }
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_header, 1U);
}

TEST(HttpServiceTest, BodyProgressTimeoutClosesStalledUpload) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    // The completed head switches timing to body progress (TR-2).
    EXPECT_EQ(harness.wire->deliver_text(id, PARTIAL_UPLOAD),
              PARTIAL_UPLOAD.size());
    ASSERT_TRUE(harness.wire->is_open(id));
    harness.wire->advance_time(4000);
    EXPECT_TRUE(harness.wire->is_open(id));
    harness.wire->advance_time(2000);
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_body, 1U);
}

// The fake clock checks both edges of the 200 ms tolerance (TR-2).
TEST(HttpServiceTest, BodyProgressTimeoutFiresWithinItsBand) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    EXPECT_EQ(harness.wire->deliver_text(id, PARTIAL_UPLOAD),
              PARTIAL_UPLOAD.size());
    harness.wire->advance_time(4800);
    EXPECT_TRUE(harness.wire->is_open(id));
    harness.wire->advance_time(400);
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_body, 1U);
}

TEST(HttpServiceTest, UnknownExpectationReturns417) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id,
                   "POST / HTTP/1.1\r\nHost: h\r\nContent-Length: 2\r\n"
                   "Expect: 200-maybe\r\n\r\nhi");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 417 Expectation Failed\r\n"));
    EXPECT_NE(response.find("Connection: close\r\n"), std::string::npos);
    EXPECT_EQ(harness.service->statistics().parse_errors_417, 1U);
}

TEST(HttpServiceTest, IdleKeepAliveConnectionTimesOut) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    round_trip(
        // Only a completed response arms the idle deadline.
        harness, id, "GET / HTTP/1.1\r\nHost: h\r\n\r\n");
    ASSERT_TRUE(harness.wire->is_open(id));

    harness.wire->advance_time(14000);
    EXPECT_TRUE(harness.wire->is_open(id));
    harness.wire->advance_time(2000);
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_idle, 1U);
}

TEST(HttpServiceTest, CompletedRequestClearsHeaderTimeout) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    round_trip(harness, id, "GET / HTTP/1.1\r\nHost: h\r\n\r\n");
    // A completed request must switch from the 5 s header deadline to
    // the 15 s idle deadline.
    harness.wire->advance_time(6000);
    EXPECT_TRUE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_header, 0U);
}

TEST(HttpServiceTest, WriteStallTimeoutClosesSlowReader) {
    Harness harness(
        /*send_capacity=*/512);
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/big", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.set_body_static(
                StaticBody::outliving_response(x_body(100000))));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    EXPECT_EQ(harness.wire->deliver_text(id, GET_BIG), GET_BIG.size());
    // The 10 s write deadline should fire without ACK progress.
    ASSERT_TRUE(harness.wire->is_open(id));
    harness.wire->advance_time(11000);
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_write, 1U);
}

// The write deadline holds 200 ms before 10 s and fires 200 ms after it,
// with no ACK in between (TR-4).
TEST(HttpServiceTest, WriteStallTimeoutFiresWithinItsBand) {
    Harness harness(/*send_capacity=*/512);
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/big", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.set_body_static(
                StaticBody::outliving_response(x_body(100000))));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    EXPECT_EQ(harness.wire->deliver_text(id, GET_BIG), GET_BIG.size());
    harness.wire->advance_time(9800);
    EXPECT_TRUE(harness.wire->is_open(id));
    harness.wire->advance_time(400);
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_write, 1U);
}

// A partial pipelined head must use the 5 s header window after the preceding
// response drains (TR-1).
TEST(HttpServiceTest,
     PartialPipelinedRequestAfterBackpressureUsesHeaderTimeout) {
    Harness harness(/*send_capacity=*/512);
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/big", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.set_body_static(
                StaticBody::outliving_response(x_body(4000))));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    EXPECT_EQ(harness.wire->deliver_text(id, GET_BIG_AND_MORE),
              GET_BIG_AND_MORE.size());
    harness.flush(id);
    ASSERT_TRUE(harness.wire->is_open(id));

    harness.wire->advance_time(
        // Six seconds separates the header and write deadlines.
        6000);
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_header, 1U);
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_write, 0U);
}

// The interim response precedes the body and final response (NR-5).
TEST(HttpServiceTest, Expect100ContinueEmittedBeforeBody) {
    Harness harness;
    std::string got;
    EXPECT_TRUE(harness.service->add_route(
        "POST", "/echo", [&](const HttpRequestView& req, HttpResponse& res) {
            got.assign(req.body.begin(), req.body.end());
            EXPECT_EQ(res.set_body("ok"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    EXPECT_EQ(harness.wire->deliver_text(id, ECHO_HEAD), ECHO_HEAD.size());
    harness.flush(id);
    const std::string interim = harness.wire->sent_text(id);
    EXPECT_NE(interim.find("HTTP/1.1 100 Continue\r\n\r\n"), std::string::npos);
    ASSERT_TRUE(harness.wire->is_open(id));

    EXPECT_EQ(harness.wire->deliver_text(id, ECHO_BODY), ECHO_BODY.size());
    harness.flush(id);
    EXPECT_EQ(got, "hello");
    const std::string full = harness.wire->sent_text(id);
    ASSERT_NE(full.find("100 Continue"), std::string::npos);
    ASSERT_NE(full.find("200 OK"), std::string::npos);
    EXPECT_LT(full.find("100 Continue"), full.find("200 OK"));
}

// HTTP/1.0 ignores the expectation (NR-5, RFC 9110 §10.1.1).
TEST(HttpServiceTest, Http10IgnoresContinueExpectation) {
    Harness harness;
    std::string got;
    EXPECT_TRUE(harness.service->add_route(
        "POST", "/echo", [&](const HttpRequestView& req, HttpResponse& res) {
            got.assign(req.body.begin(), req.body.end());
            EXPECT_EQ(res.set_body("ok"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    // The head alone must not produce an interim response.
    EXPECT_EQ(harness.wire->deliver_text(id, ECHO_HEAD_1_0),
              ECHO_HEAD_1_0.size());
    harness.flush(id);
    const std::string interim = harness.wire->sent_text(id);
    EXPECT_TRUE(interim.empty());
    ASSERT_TRUE(harness.wire->is_open(id));

    EXPECT_EQ(harness.wire->deliver_text(id, ECHO_BODY), ECHO_BODY.size());
    harness.flush(id);
    EXPECT_EQ(got, "hello");
    const std::string full = harness.wire->sent_text(id);
    EXPECT_EQ(full.find("100 Continue"), std::string::npos);
    ASSERT_NE(full.find("200 OK"), std::string::npos);
}

// The interim 100 must survive a partial write and must resume at its cursor.
// Restarting would duplicate its prefix (NR-5).
TEST(HttpServiceTest, PartiallyAcceptedContinueResumesWithoutCorruption) {
    constexpr std::string_view CONTINUE = "HTTP/1.1 100 Continue\r\n\r\n";
    auto add_routes = [](Harness& harness, std::string& got) {
        EXPECT_TRUE(harness.service->add_route(
            "GET", "/pad", [](const HttpRequestView&, HttpResponse& res) {
                EXPECT_EQ(res.set_body(std::string(256, 'p')),
                          HttpResponse::BodyResult::SET);
                return Disposition::COMPLETE;
            }));
        EXPECT_TRUE(harness.service->add_route(
            "POST", "/echo",
            [&got](const HttpRequestView& req, HttpResponse& res) {
                got.assign(req.body.begin(), req.body.end());
                EXPECT_EQ(res.set_body("ok"), HttpResponse::BodyResult::SET);
                return Disposition::COMPLETE;
            }));
    };

    std::size_t pad_size = 0;
    {
        Harness probe;
        std::string sink;
        add_routes(probe, sink);
        const ConnectionId id = probe.wire->connect();
        pad_size = round_trip(probe, id, "GET /pad HTTP/1.1\r\nHost: h\r\n\r\n")
                       .size();
    }

    // Ten bytes of credit split the interim 100 after the unacknowledged /pad
    // response.
    Harness harness(pad_size + 10);
    std::string got;
    add_routes(harness, got);
    const ConnectionId id = harness.wire->connect();
    EXPECT_EQ(harness.wire->deliver_text(id, GET_PAD), GET_PAD.size());
    EXPECT_EQ(harness.wire->deliver_text(id, ECHO_HEAD), ECHO_HEAD.size());
    EXPECT_EQ(harness.wire->send_inflight(id), pad_size + 10);

    harness.flush(id);
    EXPECT_EQ(harness.wire->deliver_text(id, ECHO_BODY), ECHO_BODY.size());
    harness.flush(id);

    const std::string full = harness.wire->sent_text(id);
    EXPECT_EQ(got, "hello");
    EXPECT_EQ(full.substr(pad_size, CONTINUE.size()), CONTINUE);
    const std::size_t first = full.find("HTTP/1.1 100");
    ASSERT_NE(first, std::string::npos);
    EXPECT_EQ(full.find("HTTP/1.1 100", first + 1), std::string::npos);
    const std::size_t final_pos = full.find("HTTP/1.1 200 OK", pad_size);
    ASSERT_NE(final_pos, std::string::npos);
    EXPECT_EQ(final_pos, pad_size + CONTINUE.size());
}

// An overflowing response head must produce 500 with Connection: close
// (BR-13).
TEST(HttpServiceTest, OversizedResponseHeadYields500NotSilentClose) {
    Harness harness;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/big", [](const HttpRequestView&, HttpResponse& res) {
            for (int i = 0; i < 12; ++i) {
                EXPECT_TRUE(res.headers.set("X-Pad-" + std::to_string(i),
                                            std::string(120, 'v')));
            }
            EXPECT_EQ(res.set_body("x"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET /big HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 500 Internal Server Error\r\n"));
    EXPECT_NE(response.find("Connection: close\r\n"), std::string::npos);
    EXPECT_FALSE(harness.wire->is_open(id));
}

// The fixed 500 replaces the handler's entire response (BR-13).
TEST(HttpServiceTest, OversizedResponseHeadSendsOnlyTheFixed500) {
    Harness harness;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/big", [](const HttpRequestView&, HttpResponse& res) {
            for (int i = 0; i < 12; ++i) {
                EXPECT_TRUE(res.headers.set("X-Pad-" + std::to_string(i),
                                            std::string(120, 'v')));
            }
            EXPECT_EQ(res.set_body("handler-body"),
                      HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET /big HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_EQ(response,
              "HTTP/1.1 500 Internal Server Error\r\n"
              "Content-Length: 0\r\nConnection: close\r\n\r\n");
    EXPECT_EQ(harness.service->statistics().responses_refused, 1U);
}

// Oversized copied bodies produce the fixed 500 without adoption (BR-14,
// AR-1).
TEST(HttpServiceTest, CopiedBodyOverTheCapIsAnswered500) {
    Harness harness;
    constexpr std::size_t CAP = HttpService::Limits::MAX_BUFFERED_BODY;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/over", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_EQ(res.set_body(std::string(CAP + 1, 'x')),
                      HttpResponse::BodyResult::REFUSED);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET /over HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_EQ(response,
              "HTTP/1.1 500 Internal Server Error\r\n"
              "Content-Length: 0\r\nConnection: close\r\n\r\n");
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().responses_refused, 1U);
}

// Direct body writes also enforce the copied-body cap (BR-14).
TEST(HttpServiceTest, ARefusedCopiedBodyIsFreedNotHeld) {
    if (!emb_util::HeapWatermark::measuring()) {
        GTEST_SKIP() << "this build cannot read the live heap";
    }
    Harness harness;
    // Below glibc's mmap threshold, uordblks counts this allocation.
    constexpr std::size_t BIG = std::size_t{64} * 1024;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/over", [](const HttpRequestView&, HttpResponse& res) {
            res.body.assign(BIG, 'x');
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::size_t before = emb_util::HeapWatermark::in_use_bytes();
    const std::string response =
        round_trip(harness, id, "GET /over HTTP/1.1\r\nHost: h\r\n\r\n");
    ASSERT_TRUE(response.starts_with("HTTP/1.1 500 "));
    EXPECT_LT(emb_util::HeapWatermark::in_use_bytes(), before + (BIG / 2));
}

// A reserved capacity above the body cap detects untrimmed adoption. The 8 B
// window keeps the response in flight during measurement (AR-1).
TEST(HttpServiceTest, SpareBodyCapacityIsNotCarriedIntoTheSlot) {
    if (!emb_util::HeapWatermark::measuring()) {
        GTEST_SKIP() << "this build cannot read the live heap";
    }
    Harness harness(/*send_capacity=*/8);
    // Below glibc's mmap threshold, uordblks counts this allocation.
    constexpr std::size_t BIG = std::size_t{64} * 1024;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/direct", [](const HttpRequestView&, HttpResponse& res) {
            res.reserve_body(BIG);
            res.body.assign({'o', 'k'});
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::size_t before = emb_util::HeapWatermark::in_use_bytes();
    EXPECT_EQ(harness.wire->deliver_text(id, GET_DIRECT), GET_DIRECT.size());
    ASSERT_GT(harness.wire->send_inflight(id),
              0U);  // One copied body within the cap may remain in flight.
    EXPECT_LE(emb_util::HeapWatermark::in_use_bytes(),
              before + HttpService::Limits::MAX_BUFFERED_BODY);
}

// The static-body control isolates copied heap from fake-transport storage
// (AR-1).
TEST(HttpServiceTest, ACopiedBodyStalledMidSendIsFreedWhenThePeerResets) {
    if (!emb_util::HeapWatermark::measuring()) {
        GTEST_SKIP() << "this build cannot read the live heap";
    }
    constexpr std::size_t CAP = HttpService::Limits::MAX_BUFFERED_BODY;
    const auto growth = [](bool copied) {
        Harness harness(/*send_capacity=*/8);
        EXPECT_TRUE(harness.service->add_route(
            "GET", "/body",
            [copied](const HttpRequestView&, HttpResponse& res) {
                if (copied) {
                    EXPECT_EQ(res.set_body(x_body(CAP)),
                              HttpResponse::BodyResult::SET);
                } else {
                    EXPECT_TRUE(res.set_body_static(
                        StaticBody::outliving_response(x_body(CAP))));
                }
                return Disposition::COMPLETE;
            }));
        const ConnectionId id = harness.wire->connect();
        const std::size_t before = emb_util::HeapWatermark::in_use_bytes();
        EXPECT_EQ(harness.wire->deliver_text(id, GET_BODY), GET_BODY.size());
        EXPECT_GT(harness.wire->send_inflight(id), 0U);
        harness.wire->reset_peer(id);
        return emb_util::HeapWatermark::in_use_bytes() - before;
    };
    const std::size_t control = growth(false);
    EXPECT_LT(growth(true), control + (CAP / 2));
}

// The fake retains sent bytes. A static-body control isolates heap held by
// the idle slot (AR-1).
TEST(HttpServiceTest, ASentCopiedBodyIsNotHeldByTheSlot) {
    if (!emb_util::HeapWatermark::measuring()) {
        GTEST_SKIP() << "this build cannot read the live heap";
    }
    constexpr std::size_t CAP = HttpService::Limits::MAX_BUFFERED_BODY;
    const auto growth = [](bool copied) {
        Harness harness;
        EXPECT_TRUE(harness.service->add_route(
            "GET", "/body",
            [copied](const HttpRequestView&, HttpResponse& res) {
                if (copied) {
                    EXPECT_EQ(res.set_body(x_body(CAP)),
                              HttpResponse::BodyResult::SET);
                } else {
                    EXPECT_TRUE(res.set_body_static(
                        StaticBody::outliving_response(x_body(CAP))));
                }
                return Disposition::COMPLETE;
            }));
        const ConnectionId id = harness.wire->connect();
        const std::size_t before = emb_util::HeapWatermark::in_use_bytes();
        {
            const std::string response = round_trip(
                harness, id, "GET /body HTTP/1.1\r\nHost: h\r\n\r\n");
            EXPECT_TRUE(response.ends_with(x_body(CAP)));
        }
        EXPECT_TRUE(harness.wire->is_open(id));
        return emb_util::HeapWatermark::in_use_bytes() - before;
    };
    const std::size_t control = growth(false);
    EXPECT_LT(growth(true), control + (CAP / 2));
}

// The at-cap body crosses several ring fills (BR-14, AR-5).
TEST(HttpServiceTest, CopiedBodyAtTheCapIsServed) {
    Harness harness(/*send_capacity=*/512);
    constexpr std::size_t CAP = HttpService::Limits::MAX_BUFFERED_BODY;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/at", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_EQ(res.set_body(std::string(CAP, 'x')),
                      HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string response =
        round_trip(harness, id, "GET /at HTTP/1.1\r\nHost: h\r\n\r\n");
    EXPECT_TRUE(response.starts_with("HTTP/1.1 200 OK\r\n"));
    EXPECT_TRUE(response.ends_with(std::string(CAP, 'x')));
    EXPECT_GT(harness.service->statistics().backpressure_events, 0U);
}

TEST(HttpServiceTest, DrainCloseLingerTimeoutFires) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    // Without ACKs, TR-5 must reclaim the connection waiting for its close to
    // drain.
    EXPECT_EQ(harness.wire->deliver_text(id, GET_ROOT_CLOSE),
              GET_ROOT_CLOSE.size());
    ASSERT_TRUE(harness.wire->is_open(id));
    harness.wire->advance_time(1500);
    EXPECT_TRUE(harness.wire->is_open(id));
    harness.wire->advance_time(1000);
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_drain, 1U);
    EXPECT_EQ(harness.service->statistics().disconnect_server_closed, 0U);
}

// Both edges of the 200 ms linger tolerance are checked (TR-5).
TEST(HttpServiceTest, DrainCloseLingerFiresWithinItsBand) {
    Harness harness;
    const ConnectionId id = harness.wire->connect();
    EXPECT_EQ(harness.wire->deliver_text(id, GET_ROOT_CLOSE),
              GET_ROOT_CLOSE.size());
    harness.wire->advance_time(1800);
    EXPECT_TRUE(harness.wire->is_open(id));
    harness.wire->advance_time(400);
    EXPECT_FALSE(harness.wire->is_open(id));
    EXPECT_EQ(harness.service->statistics().disconnect_timeout_drain, 1U);
}

// One segmented arrival keeps a CallbackScope across teardown. The pipelined
// request after Connection: close must not be served (RFC 9112 §9.6). The
// closing flag guards it before conn_for() can observe a released slot.
TEST(HttpServiceTest, PipelinedRequestBehindCloseIsNotDispatched) {
    Harness harness;
    int dispatched = 0;
    ASSERT_TRUE(harness.service->add_route(
        "GET", "/x", [&](const HttpRequestView&, HttpResponse& response) {
            ++dispatched;
            EXPECT_EQ(response.set_body("ok"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));

    const ConnectionId id = harness.connect();
    std::array<std::string_view, 2> segments{
        "GET /x HTTP/1.1\r\nHost: h\r\nConnection: close\r\n\r\n",
        "GET /x HTTP/1.1\r\nHost: h\r\n\r\n",
    };
    EXPECT_EQ(harness.wire->deliver_segmented(id, segments),
              segments[0].size() + segments[1].size());
    harness.flush(id);

    EXPECT_EQ(dispatched, 1) << "the request behind the close was served";
    EXPECT_FALSE(harness.wire->is_open(id));
}

// No request could be served without a transport (AR-17).
TEST(HttpServiceTest, NullTransportAborts) {
    // A crash on the null pointer is not the contract, so the signal is named.
    EXPECT_EXIT(
        { const HttpService service(nullptr); },
        ::testing::KilledBySignal(SIGABRT), "");
}

TEST(HttpServiceTest, MismatchedProfileBindingAborts) {
    emb_http::ProfileBinding wrong = HttpService::caller_binding();
    wrong.rx_capacity += 1;
    EXPECT_DEATH(
        {
            const HttpService service(std::make_unique<FakeTcpTransport>(),
                                      wrong);
        },
        "");
}

// conn_size and conn_align detect layout differences beyond the named profile
// fields, including fields a downstream profile might add.
TEST(HttpServiceTest, ProfileBindingDetectsSlotLayoutDrift) {
    emb_http::ProfileBinding wrong = HttpService::caller_binding();
    wrong.conn_size += 1;
    EXPECT_DEATH(
        {
            const HttpService service(std::make_unique<FakeTcpTransport>(),
                                      wrong);
        },
        "");

    emb_http::ProfileBinding misaligned = HttpService::caller_binding();
    misaligned.conn_align *= 2;
    EXPECT_DEATH(
        {
            const HttpService service(std::make_unique<FakeTcpTransport>(),
                                      misaligned);
        },
        "");
}

TEST(HttpServiceTest, MatchingProfileBindingConstructs) {
    const HttpService service(std::make_unique<FakeTcpTransport>(),
                              HttpService::caller_binding());
    EXPECT_EQ(service.active_connections(), 0U);
}

// Service-owned framing (NR-3, NR-6).

namespace {

std::size_t count_occurrences(std::string_view haystack,
                              std::string_view needle) {
    std::size_t count = 0;
    for (std::size_t at = haystack.find(needle); at != std::string_view::npos;
         at = haystack.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

}  // namespace

TEST(HttpServiceTest, HandlerSetContentLengthDoesNotReachTheWire) {
    // Echoing the unchecked handler length would consume bytes from the next
    // response.
    Harness harness;
    static constexpr std::string_view BODY = "hello";
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/lie", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.headers.set("Content-Length", "1024"));
            EXPECT_TRUE(res.set_body_static(
                StaticBody::outliving_response(BODY), "text/plain"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string resp =
        round_trip(harness, id, "GET /lie HTTP/1.1\r\nHost: x\r\n\r\n");

    EXPECT_EQ(count_occurrences(resp, "Content-Length:"), 1U);
    EXPECT_NE(resp.find("Content-Length: 5\r\n"), std::string::npos);
    EXPECT_EQ(resp.find("1024"), std::string::npos);
    const std::size_t body_start = resp.find("\r\n\r\n") + 4;
    EXPECT_EQ(resp.substr(body_start), BODY);
}

TEST(HttpServiceTest, HandlerSetContentLengthOnAGeneratorBodyIsDropped) {
    // Echoing the handler length would announce both chunked and length
    // framing.
    Harness harness;
    BoundedGenerator gen{.total = 300U};
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/stream", [&](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.headers.set("Content-Length", "300"));
            EXPECT_TRUE(
                res.set_body_generator(bounded_generator, &gen, "text/plain"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string resp =
        round_trip(harness, id, "GET /stream HTTP/1.1\r\nHost: x\r\n\r\n");

    EXPECT_EQ(resp.find("Content-Length"), std::string::npos);
    EXPECT_EQ(count_occurrences(resp, "Transfer-Encoding: chunked\r\n"), 1U);
}

TEST(HttpServiceTest, HandlerSetTransferEncodingDoesNotReachTheWire) {
    // Announcing chunked framing would make the client parse hello as a chunk
    // size.
    Harness harness;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/te", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.headers.set("Transfer-Encoding", "chunked"));
            EXPECT_TRUE(res.set_body_static(
                StaticBody::outliving_response("hello"), "text/plain"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();
    const std::string resp =
        round_trip(harness, id, "GET /te HTTP/1.1\r\nHost: x\r\n\r\n");

    EXPECT_EQ(resp.find("Transfer-Encoding"), std::string::npos);
    EXPECT_EQ(count_occurrences(resp, "Content-Length: 5\r\n"), 1U);
}

// A transport must support completion locking after server close, even when
// listen failed (AR-9).

TEST(HttpServiceTest, StopTakesTheCompletionLockAfterClosingTheServer) {
    Harness harness;
    const FakeTcpTransport& wire = *harness.wire;

    harness.service->stop();

    EXPECT_TRUE(wire.server_closed());
    EXPECT_GT(wire.completion_locks_after_close_server(), 0U);
    EXPECT_TRUE(wire.completion_lock_balanced());
}

TEST(HttpServiceTest, StopTakesTheCompletionLockWhenListenNeverSucceeded) {
    auto transport = std::make_unique<FakeTcpTransport>();
    FakeTcpTransport& wire = *transport;
    wire.set_listen_result(false);

    HttpService service(std::move(transport));
    EXPECT_FALSE(service.start(Harness::PORT));

    service.stop();

    EXPECT_GT(wire.completion_locks_taken(), 0U);
    EXPECT_TRUE(wire.completion_lock_balanced());
}

// Byte-at-a-time delivery exercises RX state across on_receive calls.
TEST(HttpServiceTest, ARequestDeliveredOneByteAtATimeIsAnsweredIdentically) {
    const std::string request =
        "POST /echo HTTP/1.1\r\nHost: h\r\nContent-Length: 5\r\n\r\nhello";

    const auto serve = [](Harness& harness) {
        EXPECT_TRUE(harness.service->add_route(
            "POST", "/echo", [](const HttpRequestView& req, HttpResponse& res) {
                EXPECT_EQ(
                    res.set_body(std::string(req.body.begin(), req.body.end())),
                    HttpResponse::BodyResult::SET);
                return Disposition::COMPLETE;
            }));
    };

    Harness whole;
    serve(whole);
    const ConnectionId whole_id = whole.wire->connect();
    const std::string expected = whole.round_trip(whole_id, request);
    ASSERT_NE(expected.find("HTTP/1.1 200"), std::string::npos);
    ASSERT_TRUE(expected.ends_with("hello"));

    Harness split;
    serve(split);
    const ConnectionId split_id = split.wire->connect();
    for (const char byte : request) {
        ASSERT_EQ(
            split.wire->deliver_text(split_id, std::string_view(&byte, 1)), 1U)
            << "the receive window closed mid-request";
    }
    split.flush(split_id);

    EXPECT_EQ(split.wire->sent_text(split_id), expected);
}

// The pipelined pair exercises incremental parsing across request boundaries.
TEST(HttpServiceTest, PipelinedRequestsDeliveredOneByteAtATimeBothAnswered) {
    int served = 0;
    Harness harness;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/a", [&served](const HttpRequestView&, HttpResponse& res) {
            EXPECT_EQ(res.set_body(std::to_string(++served)),
                      HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();

    const std::string two =
        "GET /a HTTP/1.1\r\nHost: h\r\n\r\nGET /a HTTP/1.1\r\nHost: h\r\n\r\n";
    for (const char byte : two) {
        ASSERT_EQ(harness.wire->deliver_text(id, std::string_view(&byte, 1)),
                  1U);
        harness.flush(id);  // Draining each byte keeps the receive window open.
    }

    const std::string response = harness.wire->sent_text(id);
    EXPECT_EQ(served, 2) << "both pipelined requests must reach the handler";
    const std::size_t first = response.find("HTTP/1.1 200");
    ASSERT_NE(first, std::string::npos);
    ASSERT_NE(response.find("HTTP/1.1 200", first + 1), std::string::npos);
    EXPECT_TRUE(response.ends_with("2"));
}

// The second request is partial in the first arrival. RX compaction with
// retained bytes is covered by
// DeferredTest.PipelinedRequestWaitsForTheDeferralThenIsServed.
TEST(HttpServiceTest, APipelinedRequestHeadMaySpanTwoArrivals) {
    std::vector<std::string> uris;
    Harness harness;
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/a", [&uris](const HttpRequestView& req, HttpResponse& res) {
            uris.emplace_back(req.uri);
            EXPECT_EQ(res.set_body(std::string(req.uri)),
                      HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/bb", [&uris](const HttpRequestView& req, HttpResponse& res) {
            uris.emplace_back(req.uri);
            EXPECT_EQ(res.set_body(std::string(req.uri)),
                      HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();

    const std::string first = "GET /a HTTP/1.1\r\nHost: h\r\n\r\n";
    const std::string second = "GET /bb HTTP/1.1\r\nHost: h\r\n\r\n";

    // Different URI lengths expose a boundary slip as an incorrect URI.
    const std::size_t head = 12;
    ASSERT_EQ(harness.wire->deliver_text(id, first + second.substr(0, head)),
              first.size() + head);
    harness.flush(id);
    ASSERT_EQ(uris.size(), 1U);

    ASSERT_EQ(harness.wire->deliver_text(id, second.substr(head)),
              second.size() - head);
    harness.flush(id);

    ASSERT_EQ(uris.size(), 2U) << "the split second request was not parsed";
    EXPECT_EQ(uris.at(0), "/a");
    EXPECT_EQ(uris.at(1), "/bb");
    EXPECT_TRUE(harness.wire->sent_text(id).ends_with("/bb"));
}

// The fake records the configured idle window independently of armed
// deadlines (TR-3).
TEST(HttpServiceTest, TheIdleTimeoutTheTransportIsToldFollowsTheConfig) {
    Harness harness;
    EXPECT_EQ(harness.wire->idle_timeout_seconds(),
              HttpService::KeepAliveConfig::DEFAULT_IDLE_TIMEOUT_SECONDS);

    HttpService::KeepAliveConfig cfg;
    cfg.idle_timeout_seconds = 42;
    harness.service->set_keep_alive_config(cfg);
    EXPECT_EQ(harness.wire->idle_timeout_seconds(), 42U);

    cfg.enabled = false;
    harness.service->set_keep_alive_config(cfg);
    EXPECT_EQ(harness.wire->idle_timeout_seconds(), 0U);
}

namespace {

constexpr std::string_view STATIC_BODY_TEXT =
    "0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz"
    "0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz"
    "0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz"
    "0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz"
    "0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz"
    "0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz";

// Allocations made while the service answers a static-body request and then a
// generator request. The fake wire records what it sends in vectors that grow
// by reallocation, and those reallocations count too, so the caller reads
// growth from the return value rather than assuming it away.
std::size_t allocations_in_one_turn_pair(Harness& harness, ConnectionId id) {
    constexpr std::string_view STATIC_REQUEST =
        "GET /static HTTP/1.1\r\nHost: h\r\n\r\n";
    constexpr std::string_view GENERATOR_REQUEST =
        "GET /generated HTTP/1.1\r\nHost: h\r\n\r\n";
    const emb_util::testing::AllocationGuard guard;
    EXPECT_EQ(harness.wire->deliver_text(id, STATIC_REQUEST),
              STATIC_REQUEST.size());
    harness.flush(id);
    EXPECT_EQ(harness.wire->deliver_text(id, GENERATOR_REQUEST),
              GENERATOR_REQUEST.size());
    harness.flush(id);
    return emb_util::testing::AllocationGuard::count();
}

// The capacity a vector reaches by emplace_back alone: the next power of two.
std::size_t doubled_capacity(std::size_t size) {
    std::size_t capacity = 1;
    while (capacity < size) {
        capacity *= 2;
    }
    return capacity;
}

}  // namespace

// Static-body and generator routes allocate nothing once the service is
// running (AR-1). The 256 B send capacity forces each response through several
// writable-event resumptions. The fake's own logs reallocate as they grow, so
// the test first runs unmeasured-by-assertion turns until the byte log has
// just doubled and the event log has room, then asserts zero over turns that
// fit in that room.
TEST(HttpServiceTest, StaticBodyAndGeneratorRoutesAllocateNothingAfterStart) {
    constexpr std::size_t HEADROOM = 8192;
    constexpr std::size_t EVENT_ROOM = 256;
    constexpr int MAX_WARM_UP_TURNS = 2000;
    constexpr std::size_t MEASURED_TURNS = 3;

    Harness harness(/*send_capacity=*/256);
    HttpService::KeepAliveConfig keep_alive;
    keep_alive.max_requests_per_connection = 2 * MAX_WARM_UP_TURNS + 100;
    harness.service->set_keep_alive_config(keep_alive);
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/static", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.set_body_static(
                StaticBody::outliving_response(STATIC_BODY_TEXT),
                "text/plain"));
            return Disposition::COMPLETE;
        }));
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/generated", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_TRUE(res.set_body_generator(pattern_generator, nullptr,
                                               STATIC_BODY_TEXT.size(),
                                               "application/octet-stream"));
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();

    // A lower bound on the byte log's capacity, taken when it last grew.
    std::size_t log_capacity_floor = 0;
    bool ready = false;
    for (int turn = 0; turn < MAX_WARM_UP_TURNS && !ready; ++turn) {
        const std::size_t log_before = harness.wire->sent_bytes(id).size();
        const std::size_t events_before =
            harness.wire->writable_events().size();
        const std::size_t count = allocations_in_one_turn_pair(harness, id);
        const std::size_t log_after = harness.wire->sent_bytes(id).size();
        const std::size_t events_after = harness.wire->writable_events().size();
        const bool events_grew =
            doubled_capacity(events_after) != doubled_capacity(events_before);
        if (count != 0 && !events_grew) {
            // Only the byte log can have grown. Its capacity is at least twice
            // the size it had before the turn.
            log_capacity_floor = 2 * log_before;
        }
        const std::size_t event_capacity = doubled_capacity(events_after);
        ready = log_capacity_floor > log_after &&
                log_capacity_floor - log_after >= HEADROOM &&
                event_capacity - events_after >= EVENT_ROOM;
    }
    ASSERT_TRUE(ready) << "the fake's logs never left room to measure in";

    const std::size_t before = harness.wire->sent_bytes(id).size();
    for (std::size_t turn = 0; turn < MEASURED_TURNS; ++turn) {
        EXPECT_EQ(allocations_in_one_turn_pair(harness, id), 0U)
            << "turn " << turn;
    }
    // The measured turns answered both routes in full.
    EXPECT_GT(harness.wire->sent_bytes(id).size() - before,
              MEASURED_TURNS * 2 * STATIC_BODY_TEXT.size());
    EXPECT_GT(harness.service->statistics().backpressure_events, 0U);
    EXPECT_TRUE(harness.wire->is_open(id));
}

// A pipelined burst larger than the receive window is held back by the
// transport until the service consumes bytes, so every request is answered in
// full and nothing is dropped (AR-6).
TEST(HttpServiceTest, PipelinedBurstLargerThanTheWindowIsNeverDropped) {
    constexpr std::string_view REQUEST = "GET /p HTTP/1.1\r\nHost: h\r\n\r\n";
    // Twice the active profile's window, so the burst exceeds it whatever the
    // profile.
    constexpr std::size_t REQUESTS =
        ((2 * emb_http::ADVERTISED_RX_WINDOW) / REQUEST.size()) + 1;

    Harness harness(/*send_capacity=*/64);
    HttpService::KeepAliveConfig keep_alive;
    keep_alive.max_requests_per_connection = REQUESTS + 1;
    harness.service->set_keep_alive_config(keep_alive);
    EXPECT_TRUE(harness.service->add_route(
        "GET", "/p", [](const HttpRequestView&, HttpResponse& res) {
            EXPECT_EQ(res.set_body("ok"), HttpResponse::BodyResult::SET);
            return Disposition::COMPLETE;
        }));
    const ConnectionId id = harness.wire->connect();

    std::string burst;
    for (std::size_t i = 0; i < REQUESTS; ++i) {
        burst += REQUEST;
    }
    std::size_t offset = 0;
    for (int round = 0; round < 100000 && offset < burst.size(); ++round) {
        offset += harness.wire->deliver_text(
            id, std::string_view(burst).substr(offset));
        // One acknowledgement round per delivery, not a full drain, so
        // responses stay pending and unconsumed bytes hold the window.
        harness.wire->deliver_ack(id, harness.wire->send_inflight(id));
    }
    harness.flush(id);
    ASSERT_EQ(offset, burst.size()) << "the window never reopened";

    const std::string response = harness.wire->sent_text(id);
    std::size_t answered = 0;
    for (std::size_t at = response.find("HTTP/1.1 200 OK");
         at != std::string::npos;
         at = response.find("HTTP/1.1 200 OK", at + 1)) {
        ++answered;
    }
    EXPECT_EQ(answered, REQUESTS);
    EXPECT_EQ(harness.service->statistics().rx_overflow_drops, 0U);
    EXPECT_GT(harness.service->statistics().rx_window_throttle_events, 0U);
}
