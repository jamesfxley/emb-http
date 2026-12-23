// SPDX-License-Identifier: MIT
// ServiceHarness::round_trip delivers each request in full, and flush drains
// the answer; each aborts where it cannot.
#include "emb_http/testing/service_harness.hpp"

#include <algorithm>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "emb_http/http/http_service.hpp"
#include "emb_http/http/message.hpp"

namespace {

using emb_http::Disposition;
using emb_http::HttpRequestView;
using emb_http::HttpResponse;
using emb_http::HttpService;
using emb_http::testing::ServiceHarness;

constexpr std::size_t SMALL_CAPACITY = 64;
constexpr std::string_view GET_ENDLESS =
    "GET /endless HTTP/1.1\r\nHost: test\r\n\r\n";
constexpr std::string_view GET_ROOT = "GET / HTTP/1.1\r\nHost: test\r\n\r\n";

TEST(ServiceHarnessTest, RoundTripReturnsTheAnswer) {
    const ServiceHarness harness;
    const auto id = harness.connect();
    EXPECT_NE(harness.round_trip(id, GET_ROOT).find("200 OK"),
              std::string::npos);
}

TEST(ServiceHarnessTest, RoundTripOnAClosedConnectionAborts) {
    const ServiceHarness harness;
    HttpService::KeepAliveConfig config;
    config.max_requests_per_connection = 1;
    harness.service->set_keep_alive_config(config);
    const auto id = harness.connect();
    ASSERT_NE(harness.round_trip(id, GET_ROOT).find("200 OK"),
              std::string::npos);
    ASSERT_FALSE(harness.wire->is_open(id));
    // Without the abort the text would still hold the first answer.
    EXPECT_EXIT(static_cast<void>(harness.round_trip(id, GET_ROOT)),
                ::testing::KilledBySignal(SIGABRT), "^$");
}

TEST(ServiceHarnessTest, FlushOfAnEndlessBodyAborts) {
    // A small capacity bounds what the fake records over the rounds.
    const ServiceHarness harness(SMALL_CAPACITY);
    ASSERT_TRUE(harness.service->add_route(
        "GET", "/endless", [](const HttpRequestView&, HttpResponse& res) {
            // The body is set whether or not Content-Type fits.
            static_cast<void>(res.set_body_generator(
                [](void*, std::size_t, std::span<std::uint8_t> out) {
                    std::ranges::fill(out, std::uint8_t{'x'});
                    return out.size();
                },
                nullptr));
            return Disposition::COMPLETE;
        }));
    const auto id = harness.connect();
    ASSERT_EQ(harness.wire->deliver_text(id, GET_ENDLESS), GET_ENDLESS.size());
    EXPECT_EXIT(harness.flush(id), ::testing::KilledBySignal(SIGABRT), "^$");
}

}  // namespace
