// SPDX-License-Identifier: MIT
// The bench routes over the fake transport and a fake platform (AR-3, AR-14,
// PR-2, RR-4, OR-2, OR-3, OR-4).
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "emb_http/bench/bench.hpp"
#include "emb_http/bench/platform.hpp"
#include "emb_http/config/sizing.hpp"
#include "emb_http/http/http_service.hpp"
#include "emb_http/testing/service_harness.hpp"
#include "fake_platform.hpp"

using emb_http::HttpService;
using emb_http::bench::Bench;
using emb_http::bench::PoolStats;
using emb_http::bench::testing::FakePlatform;
using Harness = emb_http::testing::ServiceHarness;
using ConnectionId = HttpService::ConnectionId;

namespace {

constexpr std::string_view HEAVY_40_CLOSE =
    "GET /heavy-deferred/40 HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
constexpr std::string_view HEAVY_1 =
    "GET /heavy-deferred/1 HTTP/1.1\r\nHost: x\r\n\r\n";
constexpr std::string_view HEAVY_5 =
    "GET /heavy-deferred/5 HTTP/1.1\r\nHost: x\r\n\r\n";
constexpr std::string_view HEAVY_3 =
    "GET /heavy-deferred/3 HTTP/1.1\r\nHost: x\r\n\r\n";

constexpr std::uint32_t TEST_UPTIME_MS = 4321;

struct Reply {
    std::string head;
    std::string body;
};

PoolStats pool(std::uint32_t avail, std::uint32_t used, std::uint32_t max,
               std::uint32_t err) {
    return {.avail = avail, .used = used, .max = max, .err = err};
}

// Split a raw response at the blank line that ends the head.
Reply split(const std::string& raw) {
    const std::size_t end = raw.find("\r\n\r\n");
    if (end == std::string::npos) {
        return {.head = raw, .body = {}};
    }
    return {.head = raw.substr(0, end), .body = raw.substr(end + 4)};
}

// Decode a chunked body, or return nullopt on any framing error.
std::optional<std::string> dechunk(std::string_view wire) {
    std::string out;
    while (true) {
        const std::size_t eol = wire.find("\r\n");
        if (eol == std::string_view::npos) {
            return std::nullopt;
        }
        const std::size_t size =
            std::stoull(std::string(wire.substr(0, eol)), nullptr, 16);
        wire.remove_prefix(eol + 2);
        if (wire.size() < size + 2) {
            return std::nullopt;
        }
        out.append(wire.substr(0, size));
        wire.remove_prefix(size + 2);
        if (size == 0) {
            return out;
        }
    }
}

std::string pattern(std::size_t n) {
    std::string out;
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(static_cast<char>('A' + (i % 26U)));
    }
    return out;
}

struct BenchTest : ::testing::Test {
    Harness harness;
    FakePlatform platform;
    Bench bench{*harness.service, platform};

    void SetUp() override { ASSERT_TRUE(bench.register_routes()); }

    // Send one request that closes its connection and return the response.
    [[nodiscard]] Reply call(std::string_view method, std::string_view path,
                             std::string_view body = {}) const {
        std::string request = std::string(method) + " " + std::string(path) +
                              " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n";
        if (!body.empty()) {
            request +=
                "Content-Length: " + std::to_string(body.size()) + "\r\n";
        }
        request += "\r\n";
        request += body;
        const ConnectionId id = harness.connect();
        return split(harness.round_trip(id, request));
    }

    [[nodiscard]] Reply get(std::string_view path) const {
        return call("GET", path);
    }
};

TEST_F(BenchTest, PingAnswersPong) {
    const Reply reply = get("/ping");
    EXPECT_NE(reply.head.find("HTTP/1.1 200 OK"), std::string::npos);
    EXPECT_EQ(reply.body, "pong");
}

TEST_F(BenchTest, PayloadServesTheAlphabetPatternAtTheRequestedSize) {
    const Reply reply = get("/payload/1000");
    EXPECT_NE(reply.head.find("Content-Length: 1000\r\n"), std::string::npos);
    EXPECT_EQ(reply.body, pattern(1000));
}

TEST_F(BenchTest, PayloadServesTheLargestSize) {
    const Reply reply = get("/payload/262144");
    EXPECT_EQ(reply.body.size(), Bench::PAYLOAD_MAX_BYTES);
    EXPECT_EQ(reply.body, pattern(Bench::PAYLOAD_MAX_BYTES));
}

TEST_F(BenchTest, PayloadRejectsASizeOutsideItsRange) {
    for (const std::string_view path :
         {"/payload/0", "/payload/262145", "/payload/abc", "/payload/12x",
          "/payload/"}) {
        const Reply reply = get(path);
        EXPECT_NE(reply.head.find("HTTP/1.1 400 Bad Request"),
                  std::string::npos)
            << path;
        EXPECT_EQ(reply.body, R"({"error":"size must be 1..262144"})") << path;
    }
}

TEST_F(BenchTest, StreamIsChunkedAndMatchesThePattern) {
    const Reply reply = get("/stream/3000");
    EXPECT_NE(reply.head.find("Transfer-Encoding: chunked"), std::string::npos);
    EXPECT_EQ(reply.head.find("Content-Length"), std::string::npos);
    EXPECT_EQ(dechunk(reply.body), pattern(3000));
}

TEST_F(BenchTest, StreamRejectsASizeOutsideItsRange) {
    EXPECT_NE(get("/stream/0").head.find("400"), std::string::npos);
    EXPECT_NE(get("/stream/262145").head.find("400"), std::string::npos);
}

TEST_F(BenchTest, StaticAndBufferedBodiesCarryTheSameBytes) {
    constexpr std::size_t SIZE = 1500;
    const Reply fixed = get("/bench/static/1500");
    const Reply copied = get("/bench/buffered/1500");
    EXPECT_EQ(fixed.body, pattern(SIZE));
    EXPECT_EQ(copied.body, pattern(SIZE));
}

TEST_F(BenchTest, StaticServesTheLargestBodyAndRejectsMore) {
    EXPECT_EQ(get("/bench/static/8192").body, pattern(Bench::BENCH_BODY_MAX));
    const Reply over = get("/bench/static/8193");
    EXPECT_NE(over.head.find("400"), std::string::npos);
    EXPECT_EQ(over.body, R"({"error":"size must be 1..8192"})");
    EXPECT_NE(get("/bench/static/0").head.find("400"), std::string::npos);
}

TEST_F(BenchTest, BufferedAnswers413OnlyAboveTheProfileCap) {
    constexpr std::size_t CAP = HttpService::Limits::MAX_BUFFERED_BODY;
    const Reply at_cap = get("/bench/buffered/" + std::to_string(CAP));
    EXPECT_NE(at_cap.head.find("200 OK"), std::string::npos);
    EXPECT_EQ(at_cap.body.size(), CAP);
    if constexpr (CAP < Bench::BENCH_BODY_MAX) {
        const Reply over = get("/bench/buffered/" + std::to_string(CAP + 1));
        EXPECT_NE(over.head.find("413 Payload Too Large"), std::string::npos);
        EXPECT_EQ(over.body, R"({"error":"over the buffered-body cap"})");
    }
}

TEST_F(BenchTest, BufferedRejectsASizeOutsideItsRange) {
    const Reply reply = get("/bench/buffered/0");
    EXPECT_NE(reply.head.find("400"), std::string::npos);
    EXPECT_EQ(reply.body, R"({"error":"size must be 1..8192"})");
}

TEST_F(BenchTest, UploadReportsTheSizeAndByteSum) {
    const Reply reply = call("POST", "/upload", "abc");
    EXPECT_EQ(reply.body, R"({"received":3,"checksum":294})");
}

TEST_F(BenchTest, UploadOfNothingReportsZero) {
    const Reply reply = call("POST", "/upload");
    EXPECT_EQ(reply.body, R"({"received":0,"checksum":0})");
}

TEST_F(BenchTest, StatsReportsTheServiceCountersAndUptime) {
    platform.uptime = TEST_UPTIME_MS;
    static_cast<void>(get("/ping"));
    static_cast<void>(get("/ping"));
    const std::string body = get("/stats").body;
    EXPECT_NE(body.find(R"("uptime_ms":4321,)"), std::string::npos) << body;
    EXPECT_NE(body.find(R"("accepts":3,)"), std::string::npos) << body;
    EXPECT_NE(body.find(R"("requests_completed":2,)"), std::string::npos)
        << body;
    EXPECT_NE(body.find(R"("pending_responses":0,)"), std::string::npos)
        << body;
    EXPECT_NE(body.find(R"("bytes_in":)"), std::string::npos) << body;
    EXPECT_NE(body.find(R"("bytes_out":)"), std::string::npos) << body;
}

TEST_F(BenchTest, StatsOmitsFreeHeapAndReportsTheRequiredFiguresAsZero) {
    const std::string body = get("/stats").body;
    EXPECT_EQ(body.find("free_heap_bytes"), std::string::npos) << body;
    for (
        const char* field :
        {R"("post_init_heap_growth_measured":true,"post_init_heap_growth_bytes":0,)",
         R"("lock_hold_samples":0,)", R"("lock_hold_within_500us":0,)",
         R"("lock_hold_max_us":0,)", R"("receive_samples":0,)",
         R"("receive_within_1ms":0,)", R"("receive_max_us":0,)",
         R"("receive_total_within_1ms":0,)", R"("receive_total_max_us":0})"}) {
        EXPECT_NE(body.find(field), std::string::npos) << field << body;
    }
}

TEST_F(BenchTest, StatsLeavesOutHeapGrowthAndSaysItIsNotMeasured) {
    platform.heap_growth_measured = false;
    // A value the platform would report must not leak into the response.
    platform.heap_growth = 77;
    const std::string body = get("/stats").body;
    EXPECT_NE(body.find(R"("post_init_heap_growth_measured":false,)"),
              std::string::npos)
        << body;
    EXPECT_EQ(body.find("post_init_heap_growth_bytes"), std::string::npos)
        << body;
}

TEST_F(BenchTest, StatsReportsEveryPlatformFieldTheAdapterSupplies) {
    platform.free_heap = 1111;
    platform.heap_growth = 22;
    platform.lock_hold = {.samples = 5, .within_500us = 4, .max_us = 700};
    platform.receive = {.samples = 9,
                        .within_1ms = 8,
                        .max_us = 1500,
                        .total_within_1ms = 7,
                        .total_max_us = 2500};
    const std::string body = get("/stats").body;
    for (
        const char* field :
        {R"("free_heap_bytes":1111)",
         R"("post_init_heap_growth_measured":true,"post_init_heap_growth_bytes":22,)",
         R"("lock_hold_samples":5)", R"("lock_hold_within_500us":4)",
         R"("lock_hold_max_us":700)", R"("receive_samples":9)",
         R"("receive_within_1ms":8)", R"("receive_max_us":1500)",
         R"("receive_total_within_1ms":7)",
         R"("receive_total_max_us":2500})"}) {
        EXPECT_NE(body.find(field), std::string::npos) << field << body;
    }
}

TEST_F(BenchTest, StatsFitsItsBufferWithEveryFieldPresent) {
    constexpr std::uint32_t MAX = std::numeric_limits<std::uint32_t>::max();
    platform.free_heap = MAX;
    platform.heap_growth = MAX;
    platform.lock_hold = {.samples = MAX, .within_500us = MAX, .max_us = MAX};
    platform.receive = {.samples = MAX,
                        .within_1ms = MAX,
                        .max_us = MAX,
                        .total_within_1ms = MAX,
                        .total_max_us = MAX};
    const Reply reply = get("/stats");
    EXPECT_NE(reply.head.find("HTTP/1.1 200 OK"), std::string::npos)
        << reply.head << reply.body.size();
    EXPECT_EQ(reply.body.back(), '}');
    EXPECT_NE(reply.body.find(R"("receive_total_max_us":4294967295})"),
              std::string::npos)
        << reply.body.size();
}

TEST_F(BenchTest, TransportStatsWithNoOptionalFieldSuppliedHoldsOnlyTheCount) {
    EXPECT_EQ(get("/transport_stats").body, R"({"alloc_failures":0})");
}

TEST_F(BenchTest, TransportStatsReportsEveryFieldTheAdapterSupplies) {
    platform.transport.alloc_failures = 1;
    platform.transport.rx_buffer_pool = pool(10, 3, 7, 4);
    platform.transport.tx_segment_pool = pool(20, 5, 9, 6);
    platform.transport.connection_pool = pool(8, 1, 2, 0);
    platform.transport.heap = pool(4096, 100, 200, 8);
    platform.transport.tcp = {.xmit = 11, .recv = 12, .drop = 13, .memerr = 14};
    EXPECT_EQ(get("/transport_stats").body,
              R"({"alloc_failures":1,)"
              R"("rx_buffer_pool":{"avail":10,"used":3,"max":7,"err":4},)"
              R"("tx_segment_pool":{"avail":20,"used":5,"max":9,"err":6},)"
              R"("connection_pool":{"avail":8,"used":1,"max":2,"err":0},)"
              R"("heap":{"avail":4096,"used":100,"max":200,"err":8},)"
              R"("tcp":{"xmit":11,"recv":12,"drop":13,"memerr":14}})");
}

TEST_F(BenchTest, TransportStatsReportsTheAllocationFailureCount) {
    platform.transport.alloc_failures = 3;
    EXPECT_EQ(get("/transport_stats").body, R"({"alloc_failures":3})");
}

TEST_F(BenchTest, TransportStatsReportsTheTcpCounters) {
    platform.transport.tcp = {.xmit = 1, .recv = 2, .drop = 3, .memerr = 4};
    const std::string body = get("/transport_stats").body;
    EXPECT_NE(body.find(R"("tcp":{"xmit":1,"recv":2,"drop":3,"memerr":4})"),
              std::string::npos)
        << body;
}

TEST_F(BenchTest, TransportStatsReportsEachPoolAloneUnderItsOwnName) {
    platform.transport.rx_buffer_pool = pool(1, 2, 3, 4);
    EXPECT_EQ(get("/transport_stats").body,
              R"({"alloc_failures":0,)"
              R"("rx_buffer_pool":{"avail":1,"used":2,"max":3,"err":4}})");
    platform.transport.rx_buffer_pool.reset();
    platform.transport.tx_segment_pool = pool(1, 2, 3, 4);
    EXPECT_EQ(get("/transport_stats").body,
              R"({"alloc_failures":0,)"
              R"("tx_segment_pool":{"avail":1,"used":2,"max":3,"err":4}})");
    platform.transport.tx_segment_pool.reset();
    platform.transport.connection_pool = pool(1, 2, 3, 4);
    EXPECT_EQ(get("/transport_stats").body,
              R"({"alloc_failures":0,)"
              R"("connection_pool":{"avail":1,"used":2,"max":3,"err":4}})");
    platform.transport.connection_pool.reset();
    platform.transport.heap = pool(1, 2, 3, 4);
    EXPECT_EQ(get("/transport_stats").body,
              R"({"alloc_failures":0,)"
              R"("heap":{"avail":1,"used":2,"max":3,"err":4}})");
}

TEST_F(BenchTest, StatsResetZeroesTheServiceAndCallsThePlatform) {
    static_cast<void>(get("/ping"));
    static_cast<void>(get("/ping"));
    ASSERT_GT(harness.service->statistics().requests_completed, 0U);
    const ConnectionId open = harness.connect();
    static_cast<void>(open);
    const Reply reply = call("POST", "/stats/reset");
    EXPECT_EQ(reply.body, R"({"ok":true,"active_connections":2})");
    EXPECT_EQ(platform.resets, 1);
    // The reset request's own connection was accepted before the reset, so
    // only its completion is counted afterwards.
    EXPECT_EQ(harness.service->statistics().accepts, 0U);
    EXPECT_EQ(harness.service->statistics().requests_completed, 1U);
}

TEST_F(BenchTest, InfoReportsTheIdentityAndTheServiceConfiguration) {
    const std::string body = get("/info").body;
    EXPECT_EQ(
        body,
        std::string(R"({"version":"1.2.3","board":"board-x",)") +
            R"("profile":"default","build_type":"Debug",)" +
            R"("tx_ring_capacity":)" +
            std::to_string(emb_http::TX_RING_CAPACITY) +
            R"(,"max_connections":)" +
            std::to_string(HttpService::MAX_CONNECTIONS) +
            R"(,"keep_alive_enabled":true,"keep_alive_idle_timeout_s":15,)" +
            R"("keep_alive_max_requests":16,"payload_max_bytes":262144})");
}

TEST_F(BenchTest, InfoReportsTheTransportFiguresOnlyWhenSupplied) {
    platform.connection_capacity = 11;
    platform.retransmission_timeout = 3000;
    const std::string body = get("/info").body;
    EXPECT_NE(body.find(R"("transport_connection_capacity":11,)"),
              std::string::npos)
        << body;
    EXPECT_NE(body.find(R"("retransmission_timeout_ms":3000,)"),
              std::string::npos)
        << body;
}

TEST_F(BenchTest, InfoOmitsTheTransportFiguresTheAdapterDoesNotSupply) {
    platform.connection_capacity = 11;
    const std::string only_capacity = get("/info").body;
    EXPECT_EQ(only_capacity.find("retransmission_timeout_ms"),
              std::string::npos);
    EXPECT_EQ(only_capacity.find("memp_num_tcp_pcb"), std::string::npos);
    platform.connection_capacity.reset();
    platform.retransmission_timeout = 3000;
    const std::string only_rto = get("/info").body;
    EXPECT_EQ(only_rto.find("transport_connection_capacity"),
              std::string::npos);
    EXPECT_EQ(only_rto.find("tcp_rto_ms"), std::string::npos);
}

TEST_F(BenchTest, InfoEndsWithTheAdapterSpecificPairs) {
    platform.pairs = {{.key = "wifi_pm", .value = 2U},
                      {.key = "radio", .value = std::string_view("a\"b")}};
    const std::string body = get("/info").body;
    EXPECT_NE(body.find(R"("payload_max_bytes":262144,"wifi_pm":2,)"
                        R"("radio":"a\"b"})"),
              std::string::npos)
        << body;
}

TEST_F(BenchTest, InfoFitsItsBufferAtTheBoundWithEveryOptionalFieldPresent) {
    using emb_http::bench::InfoPair;
    using emb_http::bench::IPlatform;
    constexpr std::uint32_t MAX = std::numeric_limits<std::uint32_t>::max();
    const std::string text(IPlatform::MAX_INFO_TEXT_BYTES, 'v');
    const std::string key(IPlatform::MAX_INFO_KEY_BYTES, 'k');
    platform.identity_value = {
        .version = text, .board = text, .profile = text, .build_type = text};
    platform.connection_capacity = MAX;
    platform.retransmission_timeout = MAX;
    for (std::size_t i = 0; i < IPlatform::MAX_INFO_PAIRS; ++i) {
        // Numbers and text alternate so both value kinds are at the bound.
        if (i % 2 == 0) {
            platform.pairs.push_back({.key = key, .value = MAX});
        } else {
            platform.pairs.push_back(
                {.key = key, .value = std::string_view(text)});
        }
    }
    const Reply reply = get("/info");
    EXPECT_NE(reply.head.find("HTTP/1.1 200 OK"), std::string::npos)
        << reply.head;
    EXPECT_EQ(reply.body.back(), '}');
    EXPECT_NE(reply.body.find(R"("retransmission_timeout_ms":4294967295,)"),
              std::string::npos)
        << reply.body;
    // The document is parsed back to its last pair, so nothing was cut.
    EXPECT_NE(reply.body.find(key + R"(":")" + text + R"("})"),
              std::string::npos)
        << reply.body;
}

TEST_F(BenchTest, LimitsReportsTheCompiledLimitsAndTimeouts) {
    using Limits = HttpService::Limits;
    harness.service->set_timeout_config(
        {.header_ms = 111, .body_ms = 222, .write_ms = 333, .handler_ms = 444});
    harness.service->set_keep_alive_config({.enabled = true,
                                            .idle_timeout_seconds = 7,
                                            .max_requests_per_connection = 5});
    const std::string body = get("/limits").body;
    const auto has = [&body](const std::string& field) {
        return body.find(field) != std::string::npos;
    };
    EXPECT_TRUE(has("\"max_uri\":" + std::to_string(Limits::MAX_URI) + ","))
        << body;
    EXPECT_TRUE(has("\"max_buffered_body\":" +
                    std::to_string(Limits::MAX_BUFFERED_BODY) + ","))
        << body;
    EXPECT_TRUE(has("\"max_connections\":" +
                    std::to_string(HttpService::MAX_CONNECTIONS) + ","))
        << body;
    EXPECT_TRUE(
        has("\"timeout_header_ms\":111,\"timeout_body_ms\":222,"
            "\"timeout_idle_ms\":7000,\"timeout_write_ms\":333,"
            "\"timeout_drain_ms\":2000,\"timeout_handler_ms\":444}"))
        << body;
}

TEST_F(BenchTest, HeavyBurnsTheRequestedTimeBeforeAnswering) {
    const Reply reply = get("/heavy/25");
    EXPECT_EQ(reply.body, "heavy");
    ASSERT_EQ(platform.burns_us.size(), 1U);
    EXPECT_EQ(platform.burns_us.front(), 25000U);
}

TEST_F(BenchTest, HeavyRejectsADurationOutsideItsRangeWithoutBurning) {
    for (const std::string_view path :
         {"/heavy/0", "/heavy/1001", "/heavy/x", "/heavy-deferred/0",
          "/heavy-deferred/1001"}) {
        const Reply reply = get(path);
        EXPECT_NE(reply.head.find("400"), std::string::npos) << path;
        EXPECT_EQ(reply.body, R"({"error":"ms must be 1..1000"})") << path;
    }
    EXPECT_TRUE(platform.burns_us.empty());
}

TEST_F(BenchTest, HeavyAcceptsTheLargestDuration) {
    static_cast<void>(get("/heavy/1000"));
    ASSERT_EQ(platform.burns_us.size(), 1U);
    EXPECT_EQ(platform.burns_us.front(), 1000000U);
}

TEST_F(BenchTest, HeavyDeferredCompletesOnlyThroughPoll) {
    const ConnectionId id = harness.connect();
    EXPECT_EQ(harness.wire->deliver_text(id, HEAVY_40_CLOSE),
              HEAVY_40_CLOSE.size());
    EXPECT_EQ(harness.service->pending_responses(), 1U);
    // Nothing completes without poll(), however often the transport runs.
    EXPECT_FALSE(harness.wire->run_pending_completions());
    EXPECT_TRUE(platform.burns_us.empty());
    EXPECT_TRUE(harness.wire->sent_text(id).empty());

    bench.poll();
    ASSERT_EQ(platform.burns_us.size(), 1U);
    EXPECT_EQ(platform.burns_us.front(), 40000U);
    EXPECT_TRUE(harness.wire->run_pending_completions());
    harness.flush(id);
    const Reply reply = split(harness.wire->sent_text(id));
    EXPECT_NE(reply.head.find("200 OK"), std::string::npos);
    EXPECT_EQ(reply.body, "heavy");
    EXPECT_EQ(harness.service->pending_responses(), 0U);

    // The work is done: a second poll burns nothing more.
    bench.poll();
    EXPECT_EQ(platform.burns_us.size(), 1U);
}

TEST_F(BenchTest, PollTakesTheSharedStateLockInBalancedBrackets) {
    const ConnectionId id = harness.connect();
    EXPECT_EQ(harness.wire->deliver_text(id, HEAVY_1), HEAVY_1.size());
    platform.locks = 0;
    platform.unlocks = 0;
    bench.poll();
    EXPECT_GT(platform.locks, 0);
    EXPECT_EQ(platform.locks, platform.unlocks);
}

TEST_F(BenchTest, PollBurnsOutsideTheSharedStateLock) {
    struct LockProbe final : emb_http::bench::testing::FakePlatform {
        int depth = 0;
        int depth_at_burn = -1;

        void burn_cpu_us(std::uint32_t us) override {
            depth_at_burn = depth;
            FakePlatform::burn_cpu_us(us);
        }

        void lock_shared_state() override {
            ++depth;
            FakePlatform::lock_shared_state();
        }

        void unlock_shared_state() override {
            --depth;
            FakePlatform::unlock_shared_state();
        }
    };

    Harness local;
    LockProbe probe;
    Bench probed{*local.service, probe};
    ASSERT_TRUE(probed.register_routes());
    const ConnectionId id = local.connect();
    EXPECT_EQ(local.wire->deliver_text(id, HEAVY_1), HEAVY_1.size());
    probed.poll();
    EXPECT_EQ(probe.depth_at_burn, 0);
}

TEST_F(BenchTest, ADeferredRequestWhoseConnectionIsGoneIsDroppedQuietly) {
    const ConnectionId id = harness.connect();
    EXPECT_EQ(harness.wire->deliver_text(id, HEAVY_5), HEAVY_5.size());
    harness.wire->reset_peer(id);
    bench.poll();
    // The burn still runs for the requested time, and the stale completion is
    // inert.
    ASSERT_EQ(platform.burns_us.size(), 1U);
    EXPECT_EQ(platform.burns_us.front(), 5000U);
    EXPECT_FALSE(harness.wire->run_pending_completions());
}

TEST_F(BenchTest, ADeferredRequestWithAFullWorkTableIsServedInline) {
    // Abandoned requests keep their table entries until poll() runs, while
    // the service frees its deferral slot with the connection.
    for (std::size_t i = 0; i < Bench::MAX_DEFERRED_WORK; ++i) {
        const ConnectionId id = harness.connect();
        EXPECT_EQ(harness.wire->deliver_text(id, HEAVY_3), HEAVY_3.size());
        harness.wire->reset_peer(id);
    }
    ASSERT_EQ(harness.service->pending_responses(), 0U);
    const Reply reply = get("/heavy-deferred/9");
    EXPECT_EQ(reply.body, "heavy");
    ASSERT_EQ(platform.burns_us.size(), 1U);
    EXPECT_EQ(platform.burns_us.front(), 9000U);
}

}  // namespace
