// SPDX-License-Identifier: MIT
// Route lookup by method and URI, with wildcards (NR-8).
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "emb_http/http/message.hpp"
#include "emb_http/http/route_table.hpp"

using emb_http::Disposition;
using emb_http::HttpRequestView;
using emb_http::HttpResponse;
using emb_http::RouteTable;

TEST(RouteTableTest, FindsExactAndWildcardMatches) {
    RouteTable routes;
    bool exact_called = false;
    bool wildcard_called = false;

    EXPECT_TRUE(routes.add_route("GET", "/status",
                                 [&](const HttpRequestView&, HttpResponse&) {
                                     exact_called = true;
                                     return Disposition::COMPLETE;
                                 }));
    EXPECT_TRUE(routes.add_route("*", "/metrics/*",
                                 [&](const HttpRequestView&, HttpResponse&) {
                                     wildcard_called = true;
                                     return Disposition::COMPLETE;
                                 }));

    const HttpRequestView dummy_request{};
    HttpResponse response{};

    const auto* exact = routes.find_route("GET", "/status");
    ASSERT_NE(exact, nullptr);
    exact->handler(dummy_request, response);
    EXPECT_TRUE(exact_called);

    const auto* wildcard = routes.find_route("POST", "/metrics/http");
    ASSERT_NE(wildcard, nullptr);
    wildcard->handler(dummy_request, response);
    EXPECT_TRUE(wildcard_called);

    EXPECT_EQ(routes.find_route("DELETE", "/missing"), nullptr);
}

TEST(RouteTableTest, MethodWildcardMatchesAnyVerb) {
    RouteTable routes;
    bool invoked = false;

    EXPECT_TRUE(routes.add_route("*", "/status*",
                                 [&](const HttpRequestView&, HttpResponse&) {
                                     invoked = true;
                                     return Disposition::COMPLETE;
                                 }));

    EXPECT_NE(routes.find_route("POST", "/status"), nullptr);
    EXPECT_NE(routes.find_route("DELETE", "/status/info"), nullptr);

    const auto* route = routes.find_route("PATCH", "/status/detail");
    ASSERT_NE(route, nullptr);

    HttpRequestView request{};
    request.uri = "/status/detail";
    HttpResponse response{};
    route->handler(request, response);

    EXPECT_TRUE(invoked);
}

TEST(RouteTableTest, MethodComparisonIsCaseInsensitive) {
    RouteTable routes;
    bool invoked = false;

    EXPECT_TRUE(routes.add_route("gEt", "/wild/*",
                                 [&](const HttpRequestView&, HttpResponse&) {
                                     invoked = true;
                                     return Disposition::COMPLETE;
                                 }));

    const auto* route = routes.find_route("GET", "/wild/path");
    ASSERT_NE(route, nullptr);

    HttpRequestView request{};
    request.uri = "/wild/path";
    HttpResponse response{};
    route->handler(request, response);

    EXPECT_TRUE(invoked);
}

TEST(RouteTableTest, MethodComparisonRejectsDifferentMethods) {
    RouteTable routes;
    EXPECT_TRUE(routes.add_route("PUT", "/wild/*",
                                 [](const HttpRequestView&, HttpResponse&) {
                                     return Disposition::COMPLETE;
                                 }));

    EXPECT_EQ(routes.find_route("GET", "/wild/path"), nullptr);
}

TEST(RouteTableTest, ReRegistrationReplacesHandler) {
    RouteTable routes;
    int which = 0;
    EXPECT_TRUE(routes.add_route("GET", "/x",
                                 [&](const HttpRequestView&, HttpResponse&) {
                                     which = 1;
                                     return Disposition::COMPLETE;
                                 }));
    EXPECT_TRUE(routes.add_route("GET", "/x",
                                 [&](const HttpRequestView&, HttpResponse&) {
                                     which = 2;
                                     return Disposition::COMPLETE;
                                 }));

    const auto* route = routes.find_route("GET", "/x");
    ASSERT_NE(route, nullptr);
    const HttpRequestView request{};
    HttpResponse response{};
    route->handler(request, response);
    EXPECT_EQ(which, 2);
}

TEST(RouteTableTest, ExactMatchWinsOverWildcard) {
    RouteTable routes;
    bool exact_called = false;
    bool wildcard_called = false;
    EXPECT_TRUE(routes.add_route("GET", "/api/*",
                                 [&](const HttpRequestView&, HttpResponse&) {
                                     wildcard_called = true;
                                     return Disposition::COMPLETE;
                                 }));
    EXPECT_TRUE(routes.add_route("GET", "/api/v1",
                                 [&](const HttpRequestView&, HttpResponse&) {
                                     exact_called = true;
                                     return Disposition::COMPLETE;
                                 }));

    const auto* route = routes.find_route("GET", "/api/v1");
    ASSERT_NE(route, nullptr);
    const HttpRequestView request{};
    HttpResponse response{};
    route->handler(request, response);
    EXPECT_TRUE(exact_called);
    EXPECT_FALSE(wildcard_called);

    EXPECT_EQ(routes.find_route("POST", "/api/v1"), nullptr);
    EXPECT_EQ(routes.find_route("POST", "/api/other"), nullptr);
    EXPECT_NE(routes.find_route("GET", "/api/other"), nullptr);
}

TEST(RouteTableTest, StoresAMethodOfExactlyMethodCapacityCharacters) {
    // A method at METHOD_CAPACITY must register without truncation (BR-2).
    RouteTable routes;
    const std::string method(RouteTable::METHOD_CAPACITY, 'M');

    EXPECT_TRUE(routes.add_route(method, "/long-method",
                                 [](const HttpRequestView&, HttpResponse&) {
                                     return Disposition::COMPLETE;
                                 }));
    EXPECT_NE(routes.find_route(method, "/long-method"), nullptr);

    // Truncation could route the shorter token by accident.
    const std::string too_long(RouteTable::METHOD_CAPACITY + 1, 'M');
    EXPECT_FALSE(routes.add_route(too_long, "/too-long",
                                  [](const HttpRequestView&, HttpResponse&) {
                                      return Disposition::COMPLETE;
                                  }));
    EXPECT_EQ(routes.find_route(too_long, "/too-long"), nullptr);
}

TEST(RouteTableTest, RejectsAnOverlongPattern) {
    // A truncated pattern could route another URI (AR-17). The table stores
    // patterns of up to 128 characters.
    RouteTable routes;
    const auto handler = [](const HttpRequestView&, HttpResponse&) {
        return Disposition::COMPLETE;
    };
    const std::string longest = "/" + std::string(127, 'u');

    EXPECT_TRUE(routes.add_route("GET", longest, handler));
    EXPECT_NE(routes.find_route("GET", longest), nullptr);
    EXPECT_FALSE(routes.add_route("GET", longest + "u", handler));
    EXPECT_EQ(routes.find_route("GET", longest + "u"), nullptr);
}
