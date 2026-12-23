// SPDX-License-Identifier: MIT
// Header storage: case-insensitive names, combined repeats and refused
// overflow (BR-7, NR-10).
#include <cstddef>
#include <string>

#include <gtest/gtest.h>

#include "emb_http/http/headers.hpp"

using emb_http::HttpHeaders;

TEST(HttpHeadersTest, StoresAndOverridesCaseInsensitively) {
    HttpHeaders headers;
    EXPECT_TRUE(headers.set("Content-Type", "text/plain"));
    EXPECT_TRUE(headers.set("content-length", "42"));

    EXPECT_TRUE(headers.has("CONTENT-TYPE"));
    EXPECT_EQ(headers.get("content-length"), "42");

    EXPECT_TRUE(headers.set("Content-Length", "7"));
    EXPECT_EQ(headers.get("CONTENT-LENGTH"), "7");

    headers.clear();
    EXPECT_FALSE(headers.has("content-type"));
    EXPECT_EQ(headers.size(), 0U);
}

TEST(HttpHeadersTest, AddCombinesRepeatedNamesAsList) {
    HttpHeaders headers;
    EXPECT_TRUE(headers.add("Accept", "text/html"));
    EXPECT_TRUE(headers.add("accept", "text/plain"));
    EXPECT_EQ(headers.get("Accept"), "text/html, text/plain");
    EXPECT_EQ(headers.size(), 1U);

    EXPECT_TRUE(headers.add("X-Empty", ""));
    EXPECT_TRUE(headers.add("X-Empty", "v"));
    EXPECT_EQ(headers.get("X-Empty"), "v");
}

TEST(HttpHeadersTest, AddFailsWholeWhenCombinedValueOverflows) {
    HttpHeaders headers;
    const std::string long_value(HttpHeaders::MAX_HEADER_VALUE - 4, 'a');
    ASSERT_TRUE(headers.add("X", long_value));
    // Overflow leaves the combined value unchanged (BR-7).
    EXPECT_FALSE(headers.add("X", "bbbb"));
    EXPECT_EQ(headers.get("X"), long_value);
}

TEST(HttpHeadersTest, StoresNameAndValueOfExactlyTheAdvertisedCap) {
    HttpHeaders headers;
    const std::string name(HttpHeaders::MAX_HEADER_NAME, 'n');
    const std::string value(HttpHeaders::MAX_HEADER_VALUE, 'v');

    EXPECT_TRUE(headers.set(name, value));
    EXPECT_EQ(headers.get(name), value);
    EXPECT_EQ(headers.size(), 1U);
}

TEST(HttpHeadersTest, RejectsOverlongNameOrValueWithoutStoringAnything) {
    // A rejected store must leave no truncated entry (BR-7).
    HttpHeaders headers;
    const std::string long_name(HttpHeaders::MAX_HEADER_NAME + 1, 'n');
    const std::string long_value(HttpHeaders::MAX_HEADER_VALUE + 1, 'v');

    EXPECT_FALSE(headers.set(long_name, "v"));
    EXPECT_EQ(headers.size(), 0U);
    EXPECT_FALSE(headers.has(long_name));

    EXPECT_FALSE(headers.set("X", long_value));
    EXPECT_EQ(headers.size(), 0U);
    EXPECT_FALSE(headers.has("X"));

    EXPECT_FALSE(headers.add(long_name, "v"));
    EXPECT_EQ(headers.size(), 0U);
}

TEST(HttpHeadersTest, RejectsAHeaderBeyondTheTableCap) {
    // A full table refuses a new name and still replaces a stored one (BR-7,
    // AR-17).
    HttpHeaders headers;
    for (std::size_t i = 0; i < HttpHeaders::MAX_HEADERS; ++i) {
        ASSERT_TRUE(headers.set("N" + std::to_string(i), "v"));
    }
    EXPECT_FALSE(headers.set("Extra", "v"));
    EXPECT_FALSE(headers.add("Extra", "v"));
    EXPECT_FALSE(headers.has("Extra"));
    EXPECT_TRUE(headers.set("N0", "w"));
    EXPECT_EQ(headers.size(), HttpHeaders::MAX_HEADERS);
}

TEST(HttpHeadersTest, RejectedOverwriteLeavesTheStoredValueIntact) {
    // Truncation before failure would corrupt the existing value.
    HttpHeaders headers;
    const std::string long_value(HttpHeaders::MAX_HEADER_VALUE + 1, 'v');
    ASSERT_TRUE(headers.set("X", "original"));

    EXPECT_FALSE(headers.set("X", long_value));
    EXPECT_EQ(headers.get("X"), "original");
    EXPECT_EQ(headers.size(), 1U);
}

TEST(HttpHeadersTest, RejectedAddIntoAnEmptyValueLeavesItEmpty) {
    HttpHeaders headers;
    const std::string long_value(HttpHeaders::MAX_HEADER_VALUE + 1, 'v');
    ASSERT_TRUE(headers.add("X-Empty", ""));

    EXPECT_FALSE(headers.add("X-Empty", long_value));
    EXPECT_EQ(headers.get("X-Empty"), "");
    EXPECT_EQ(headers.size(), 1U);
}

TEST(HttpHeadersTest, HasSeesHeaderWithEmptyValue) {
    HttpHeaders headers;
    EXPECT_TRUE(headers.set("X-Flag", ""));
    EXPECT_TRUE(headers.has("X-Flag"));
    EXPECT_FALSE(headers.has("X-Other"));
}
