// SPDX-License-Identifier: MIT
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "emb_http/http/http_service.hpp"
#include "emb_http/http/message.hpp"
#include "emb_http/tcp/tcp_transport.hpp"
#include "emb_http/testing/fake_tcp_transport.hpp"

/// The small transmit buffer forces backpressure while fuzzing the request
/// lifecycle.

namespace {

using emb_http::Disposition;
using emb_http::HttpRequestView;
using emb_http::HttpResponse;
using emb_http::HttpService;
using emb_http::StaticBody;
using emb_http::testing::FakeTcpTransport;
using ConnectionId = emb_http::ITcpTransport::ConnectionId;

std::size_t stream_body(void* /*ctx*/, std::size_t offset,
                        std::span<std::uint8_t> out) {
    constexpr std::size_t TOTAL = 5000;
    if (offset >= TOTAL) {
        return 0;
    }
    const std::size_t n = std::min(out.size(), TOTAL - offset);
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = static_cast<std::uint8_t>('a' + ((offset + i) % 26U));
    }
    return n;
}

// The static body keeps completion allocation-free (AR-9).
void fill_deferred(void* /*ctx*/, HttpResponse& res) {
    // Nothing here depends on Content-Type.
    static_cast<void>(res.set_body_static(
        StaticBody::outliving_response("deferred"), "text/plain"));
}

}  // namespace

// readability-identifier-naming: libFuzzer fixes the entry-point name.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size) {
    auto transport = std::make_unique<FakeTcpTransport>();
    FakeTcpTransport* wire = transport.get();
    // Small transmit buffer so responses stall and resume (backpressure paths).
    wire->set_send_capacity(64);
    HttpService service(std::move(transport));
    std::vector<emb_http::RequestId> deferred;
    // Registration failure indicates a harness error, independent of fuzz
    // input.
    const bool routes_registered =
        service.add_route("GET", "/s",
                          [](const HttpRequestView&, HttpResponse& res) {
                              // Nothing here depends on Content-Type.
                              static_cast<void>(res.set_body_static(
                                  StaticBody::outliving_response("static-body"),
                                  "text/plain"));
                              return Disposition::COMPLETE;
                          }) &&
        service.add_route(
            "GET", "/g",
            [](const HttpRequestView&, HttpResponse& res) {
                // Nothing here depends on Content-Type.
                static_cast<void>(res.set_body_generator(
                    stream_body, nullptr, "application/octet-stream"));
                return Disposition::COMPLETE;
            }) &&
        service.add_route("POST", "/e",
                          [](const HttpRequestView& req, HttpResponse& res) {
                              // A body over the cap is answered with the fixed
                              // 500, a path the fuzzer is meant to reach
                              // (BR-14).
                              static_cast<void>(res.set_body(std::string(
                                  req.body.begin(), req.body.end())));
                              return Disposition::COMPLETE;
                          }) &&
        // The parked route exercises queued input, teardown and possibly
        // stale completion (AR-9).
        service.add_route(
            "GET", "/d",
            [&deferred](const HttpRequestView& req, HttpResponse&) {
                deferred.push_back(req.request);
                return Disposition::PENDING;
            });
    if (!routes_registered) {
        std::abort();
    }
    // The fake binds unless told otherwise, so failure is a harness error.
    if (!service.start(80)) {
        std::abort();
    }

    const ConnectionId id = wire->connect();
    const std::span<const std::uint8_t> input(data, size);

    std::size_t off = 0;
    while (off < input.size() && wire->is_open(id)) {
        const std::size_t chunk =
            std::min<std::size_t>(1U + (input[off] % 7U), input.size() - off);
        const std::size_t delivered =
            wire->deliver(id, input.subspan(off, chunk));
        off += delivered;

        const std::size_t inflight = wire->send_inflight(id);
        if (inflight > 0) {
            wire->deliver_ack(id, inflight);  // resume a backpressured response
        } else if (delivered == 0) {
            break;  // receive window closed with nothing to drain
        }
    }

    // A stale respond() has to be inert (AR-4, AR-9). A duplicate completion
    // must also be inert.
    for (const emb_http::RequestId parked : deferred) {
        // The input decides whether the request is still live, so neither
        // respond() result, nor whether a completion is pending, is fixed.
        static_cast<void>(service.respond(parked, &fill_deferred, nullptr));
        static_cast<void>(service.respond(parked, &fill_deferred, nullptr));
        static_cast<void>(wire->run_pending_completions());
    }

    // Finite route output bounds this drain loop.
    while (wire->is_open(id) && wire->send_inflight(id) > 0) {
        wire->deliver_ack(id, wire->send_inflight(id));
    }
    return 0;
}
