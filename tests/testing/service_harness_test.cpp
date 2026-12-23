// SPDX-License-Identifier: MIT
// ServiceHarness::round_trip delivers each request in full or aborts.
#include "emb_http/testing/service_harness.hpp"

#include <csignal>
#include <string>

#include <gtest/gtest.h>

#include "emb_http/http/http_service.hpp"

namespace {

using emb_http::HttpService;
using emb_http::testing::ServiceHarness;

constexpr const char* GET_ROOT = "GET / HTTP/1.1\r\nHost: test\r\n\r\n";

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

}  // namespace
