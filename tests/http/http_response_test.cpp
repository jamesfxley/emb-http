// SPDX-License-Identifier: MIT
// HttpResponse body storage and reset (AR-1, BR-14).
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <gtest/gtest.h>

#include "emb_http/config/profile.hpp"
#include "emb_http/http/headers.hpp"
#include "emb_http/http/message.hpp"
#include "emb_util/testing/allocation_counter.hpp"

// Exactly one translation unit per executable may include
// allocation_operators.ipp. Its non-inline replacement operators would
// otherwise cause duplicate symbols.
#include "emb_util/testing/allocation_operators.ipp"  // IWYU pragma: keep, it defines the replaced operators

using emb_http::HttpResponse;

using emb_http::HttpHeaders;
using emb_http::StaticBody;

TEST(HttpResponseTest, SetsBodyAndContentTypeFromString) {
    HttpResponse response;
    EXPECT_EQ(response.set_body("payload", "text/plain"),
              HttpResponse::BodyResult::SET);

    ASSERT_EQ(response.body.size(), 7U);
    const std::string body(response.body.begin(), response.body.end());
    EXPECT_EQ(body, "payload");
    EXPECT_EQ(response.headers.get("Content-Type"), "text/plain");
}

TEST(HttpResponseTest, SetsBinaryBodyAndContentType) {
    HttpResponse response;
    std::vector<std::uint8_t> bytes{1, 2, 3, 4};
    EXPECT_EQ(response.set_body(bytes, "application/octet-stream"),
              HttpResponse::BodyResult::SET);

    EXPECT_EQ(response.body, bytes);
    EXPECT_EQ(response.headers.get("content-type"), "application/octet-stream");
}

// No allocation occurs before an oversized copied body is rejected (BR-14,
// AR-1).
TEST(HttpResponseTest, SetBodyOverTheCapAllocatesNothing) {
    constexpr std::size_t CAP =
        EMB_HTTP_ACTIVE_PROFILE::Limits::MAX_BUFFERED_BODY;
    HttpResponse res;
    EXPECT_EQ(res.set_body(std::string(16, 'a')),
              HttpResponse::BodyResult::SET);
    const std::string over(CAP + 1, 'x');
    HttpResponse::BodyResult result{};
    {
        const emb_util::testing::AllocationGuard guard;
        result = res.set_body(over);
        EXPECT_EQ(emb_util::testing::AllocationGuard::count(), 0U);
    }
    EXPECT_EQ(result, HttpResponse::BodyResult::REFUSED);
    EXPECT_TRUE(res.body_refused);
    EXPECT_EQ(res.body.capacity(), 0U);

    const std::vector<std::uint8_t> bytes(CAP + 1, 0x55);
    HttpResponse binary;
    EXPECT_EQ(binary.set_body(std::span<const std::uint8_t>(bytes)),
              HttpResponse::BodyResult::REFUSED);
    EXPECT_TRUE(binary.body_refused);
    EXPECT_EQ(binary.body.capacity(), 0U);
}

TEST(HttpResponseTest, SetBodyAtTheCapIsCopiedAndClearsARefusal) {
    constexpr std::size_t CAP =
        EMB_HTTP_ACTIVE_PROFILE::Limits::MAX_BUFFERED_BODY;
    HttpResponse res;
    EXPECT_EQ(res.set_body(std::string(CAP + 1, 'x')),
              HttpResponse::BodyResult::REFUSED);
    ASSERT_TRUE(res.body_refused);
    EXPECT_EQ(res.set_body(std::string(CAP, 'x')),
              HttpResponse::BodyResult::SET);
    EXPECT_FALSE(res.body_refused);
    EXPECT_EQ(res.body.size(), CAP);
}

// The result distinguishes body rejection from a missing Content-Type
// (BR-14).
TEST(HttpResponseTest, SetBodyReportsWhatItDid) {
    HttpResponse res;
    EXPECT_EQ(res.set_body("ok"), HttpResponse::BodyResult::SET);
    const std::string long_type(HttpHeaders::MAX_HEADER_VALUE + 1, 't');
    EXPECT_EQ(res.set_body("ok", long_type),
              HttpResponse::BodyResult::CONTENT_TYPE_DROPPED);
    EXPECT_EQ(res.body.size(), 2U);
}

TEST(HttpResponseTest, ResetReleasesTheBodyBufferInsteadOfKeepingCapacity) {
    HttpResponse response;
    response.reserve_body(4096);
    ASSERT_GE(response.body.capacity(), 4096U);

    response.reset();

    // The capacity has to be freed. Clearing alone retains heap outside the
    // copied-body bound (AR-1).
    EXPECT_EQ(response.body.capacity(), 0U);
    EXPECT_TRUE(response.body.empty());
}

// An implicit span conversion would let recycled request storage back a
// response (AR-11).
TEST(HttpResponseTest, ARequestViewCannotBecomeAStaticBody) {
    static_assert(
        !std::convertible_to<std::span<const std::uint8_t>, StaticBody>);
    static_assert(!std::convertible_to<std::string_view, StaticBody>);
    static_assert(
        !std::is_constructible_v<StaticBody, std::span<const std::uint8_t>>);
    // This runs at run time: the char-to-byte reinterpretation is not allowed
    // in constant evaluation.
    EXPECT_EQ(StaticBody::outliving_response(std::string_view("abc")).size(),
              3U);
    EXPECT_EQ(StaticBody::outliving_response(std::string_view("xy")).size(),
              2U);
}

TEST(HttpResponseTest, ResetRestoresEveryFieldToItsDefault) {
    HttpResponse response;
    response.status_code = HttpResponse::STATUS_NOT_FOUND;
    ASSERT_TRUE(response.status_text.assign("Not Found"));
    EXPECT_TRUE(response.headers.set("X-Trace", "abc"));
    EXPECT_TRUE(response.set_body_static(
        StaticBody::outliving_response("cached"), "text/plain"));

    response.reset();

    EXPECT_EQ(response.status_code, HttpResponse::STATUS_OK);
    EXPECT_EQ(response.status_text.view(), "OK");
    EXPECT_EQ(response.headers.size(), 0U);
    EXPECT_EQ(response.body_mode, HttpResponse::BodyMode::BUFFERED);
    EXPECT_TRUE(response.static_body.empty());
    EXPECT_EQ(response.generator, nullptr);
    EXPECT_EQ(response.generator_ctx, nullptr);
    EXPECT_EQ(response.generator_length, 0U);
    // A stale body source would serve the previous request's body.
    EXPECT_EQ(response.body_size(), 0U);
}
