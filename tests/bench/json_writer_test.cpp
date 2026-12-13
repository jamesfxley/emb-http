// SPDX-License-Identifier: MIT
// The fixed-buffer JSON writer behind every bench route (AR-14).
#include "emb_http/bench/detail/json_writer.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <string_view>

using emb_http::bench::detail::JsonWriter;

namespace {

TEST(JsonWriterTest, WritesNestedObjectsWithCommasBetweenSiblings) {
    std::array<char, 128> buffer{};
    JsonWriter json(buffer);
    json.begin_object();
    json.number("a", 1);
    json.begin_object("b");
    json.flag("c", true);
    json.text("d", "x");
    json.end_object();
    json.number("e", std::numeric_limits<std::uint64_t>::max());
    json.end_object();
    ASSERT_TRUE(json.ok());
    EXPECT_EQ(json.view(),
              R"({"a":1,"b":{"c":true,"d":"x"},"e":18446744073709551615})");
}

TEST(JsonWriterTest, EscapesQuotesBackslashesAndControlCharacters) {
    std::array<char, 128> buffer{};
    JsonWriter json(buffer);
    json.begin_object();
    json.text("k\"", "a\"b\\c\n\x1f");
    json.end_object();
    ASSERT_TRUE(json.ok());
    EXPECT_EQ(json.view(), R"({"k\"":"a\"b\\c\u000a\u001f"})");
}

TEST(JsonWriterTest, SpaceAndDeletePassThroughUnescaped) {
    std::array<char, 32> buffer{};
    JsonWriter json(buffer);
    json.begin_object();
    // 0x20 is the first byte JSON allows unescaped; 0x7f needs no escape.
    json.text("a b", " \x7f");
    json.end_object();
    ASSERT_TRUE(json.ok());
    EXPECT_EQ(json.view(), "{\"a b\":\" \x7f\"}");
}

TEST(JsonWriterTest, AKeylessObjectAfterASiblingIsSeparatedByAComma) {
    std::array<char, 32> buffer{};
    JsonWriter json(buffer);
    json.begin_object();
    json.end_object();
    json.begin_object();
    json.end_object();
    ASSERT_TRUE(json.ok());
    EXPECT_EQ(json.view(), "{},{}");
}

TEST(JsonWriterTest, BytesAbove0x7fPassThroughUnchanged) {
    std::array<char, 64> buffer{};
    JsonWriter json(buffer);
    json.begin_object();
    // U+00E9 and U+20AC in UTF-8, with a lone 0xff byte.
    json.text("k", "\xc3\xa9\xe2\x82\xac\xff");
    json.end_object();
    ASSERT_TRUE(json.ok());
    EXPECT_EQ(json.view(), "{\"k\":\"\xc3\xa9\xe2\x82\xac\xff\"}");
}

TEST(JsonWriterTest, AFalseFlagIsWrittenAsFalse) {
    std::array<char, 32> buffer{};
    JsonWriter json(buffer);
    json.begin_object();
    json.flag("f", false);
    json.end_object();
    EXPECT_EQ(json.view(), R"({"f":false})");
}

TEST(JsonWriterTest, ADocumentThatDoesNotFitFailsInsteadOfTruncating) {
    std::array<char, 8> buffer{};
    JsonWriter json(buffer);
    json.begin_object();
    json.number("abcdefgh", 1);
    json.end_object();
    EXPECT_FALSE(json.ok());
}

TEST(JsonWriterTest, ADocumentThatFillsTheBufferExactlyIsAccepted) {
    std::array<char, 8> buffer{};
    JsonWriter json(buffer);
    json.begin_object();
    json.number("ab", 1);
    json.end_object();
    ASSERT_TRUE(json.ok());
    EXPECT_EQ(json.view(), R"({"ab":1})");
}

}  // namespace
