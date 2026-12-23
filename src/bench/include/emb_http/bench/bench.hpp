// SPDX-License-Identifier: MIT
#pragma once

/// \file bench.hpp
/// The benchmark routes every adapter serves, so one driver measures them all
/// (AR-14). Measured values differ between adapters; the routes and the
/// quantities they report do not.

#include <array>
#include <cstddef>
#include <cstdint>

#include "emb_http/bench/platform.hpp"
#include "emb_http/http/http_service.hpp"
#include "emb_http/http/message.hpp"

namespace emb_http::bench {

/// Registers the benchmark routes on an HttpService and completes deferred
/// work.
///
/// Routes: `GET /ping`, `/payload/<n>`, `/heavy/<ms>`, `/heavy-deferred/<ms>`,
/// `/stream/<n>`, `/bench/static/<n>`, `/bench/buffered/<n>`, `/stats`,
/// `/transport_stats`, `/info` and `/limits`; `POST /upload` and
/// `/stats/reset`.
///
/// The object holds the service and the platform by reference and registers
/// handlers that refer to itself, so it neither copies nor moves and must
/// outlive the service's use of its routes.
class Bench {
   public:
    /// Largest `/payload/<n>` and `/stream/<n>` size in bytes. It exceeds the
    /// transmit ring so a response needs several writable events (PR-8).
    static constexpr std::uint32_t PAYLOAD_MAX_BYTES = 256U * 1024U;

    /// Largest `/bench/static/<n>` and `/bench/buffered/<n>` size in bytes.
    /// It matches the P8-RP2350 copied-body cap, and `/bench/buffered/<n>`
    /// answers 413 above the active profile's cap (BR-14).
    static constexpr std::size_t BENCH_BODY_MAX = 8192;

    /// Longest `/heavy/<ms>` and `/heavy-deferred/<ms>` burn in milliseconds.
    static constexpr std::uint32_t HEAVY_MAX_MS = 1000;

    /// Deferred work the bench can hold, matching the service's deferral cap
    /// (BR-12).
    static constexpr std::size_t MAX_DEFERRED_WORK = HttpService::MAX_PENDING;

    /// Serve from service, reading identity and counters from platform.
    Bench(HttpService& service, IPlatform& platform) noexcept
        : service_(service), platform_(platform) {}

    Bench(const Bench&) = delete;
    Bench& operator=(const Bench&) = delete;
    Bench(Bench&&) = delete;
    Bench& operator=(Bench&&) = delete;
    ~Bench() = default;

    /// Register every route. Call before HttpService::start().
    /// \return false if the service rejected a route, in which case the
    /// others are still registered.
    [[nodiscard]] bool register_routes();

    /// Complete `/heavy-deferred/<ms>` requests recorded since the last call:
    /// burn the requested time, then resolve each request through
    /// HttpService::respond(). Call it from the adapter's main loop, outside
    /// the transport's callbacks, so the burn does not hold up network
    /// processing (AR-9).
    void poll();

   private:
    // One deferred request. The RequestId outlives the discarded response
    // object (AR-9).
    struct DeferredWork {
        RequestId id{};
        std::uint32_t burn_ms = 0;
        bool held = false;
    };

    // Largest JSON document any route writes, with every optional field
    // present.
    static constexpr std::size_t SCRATCH_BYTES = 2048;

    void handle_upload(const HttpRequestView& req, HttpResponse& res);
    void handle_stats(HttpResponse& res);
    void handle_transport_stats(HttpResponse& res);
    void handle_stats_reset(HttpResponse& res);
    void handle_info(HttpResponse& res);
    void handle_limits(HttpResponse& res);
    void handle_heavy(const HttpRequestView& req, HttpResponse& res);
    Disposition handle_heavy_deferred(const HttpRequestView& req,
                                      HttpResponse& res);

    HttpService& service_;
    IPlatform& platform_;
    // The routes run one at a time on the transport's context, so one buffer
    // serves them all and no frame holds a document.
    std::array<char, SCRATCH_BYTES> scratch_{};
    std::array<DeferredWork, MAX_DEFERRED_WORK> deferred_{};
};

}  // namespace emb_http::bench
