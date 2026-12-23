// SPDX-License-Identifier: MIT
// Every knob of a sizing profile and of its limits policy is a std::size_t,
// and none may be missing (AR-19).
#include <cstddef>
#include <cstdint>

#include <gtest/gtest.h>

#include "emb_http/config/limits.hpp"
#include "emb_http/config/profile.hpp"

namespace {

using emb_http::DefaultHttpLimits;
using emb_http::DefaultHttpProfile;
using emb_http::HttpLimits;
using emb_http::HttpProfile;

// Each type below differs from a valid one in the type of one knob, which it
// declares over the inherited member.
struct SignedMaxRequestLine : DefaultHttpLimits {
    static constexpr int MAX_REQUEST_LINE = 1;
};

struct SignedMaxMethod : DefaultHttpLimits {
    static constexpr int MAX_METHOD = 1;
};

struct SignedMaxUri : DefaultHttpLimits {
    static constexpr int MAX_URI = 1;
};

struct SignedMaxVersion : DefaultHttpLimits {
    static constexpr int MAX_VERSION = 1;
};

struct SignedMaxHeaderLine : DefaultHttpLimits {
    static constexpr int MAX_HEADER_LINE = 1;
};

struct SignedMaxHeaders : DefaultHttpLimits {
    static constexpr int MAX_HEADERS = 1;
};

struct SignedMaxRequestHead : DefaultHttpLimits {
    static constexpr int MAX_REQUEST_HEAD = 1;
};

struct SignedMaxBufferedBody : DefaultHttpLimits {
    static constexpr int MAX_BUFFERED_BODY = 1;
};

struct SignedMaxConnections : DefaultHttpProfile {
    static constexpr int MAX_CONNECTIONS = 1;
};

struct SignedMaxPendingResponses : DefaultHttpProfile {
    static constexpr int MAX_PENDING_RESPONSES = 1;
};

struct SignedHeadCapacity : DefaultHttpProfile {
    static constexpr int HEAD_CAPACITY = 1;
};

struct SignedGeneratorChunk : DefaultHttpProfile {
    static constexpr int GENERATOR_CHUNK = 1;
};

struct SignedRxCapacity : DefaultHttpProfile {
    static constexpr int RX_CAPACITY = 1;
};

struct UnsignedOfAnotherWidth : DefaultHttpProfile {
    static constexpr std::uint16_t HEAD_CAPACITY = 1024;
};

template <typename L>
struct WithLimits : DefaultHttpProfile {
    using Limits = L;
};

// A policy cannot drop an inherited member, so each of these states every knob
// but one.
struct LimitsWithoutBodyCap {
    static constexpr std::size_t MAX_REQUEST_LINE = 1;
    static constexpr std::size_t MAX_METHOD = 1;
    static constexpr std::size_t MAX_URI = 1;
    static constexpr std::size_t MAX_VERSION = 1;
    static constexpr std::size_t MAX_HEADER_LINE = 1;
    static constexpr std::size_t MAX_HEADERS = 1;
    static constexpr std::size_t MAX_REQUEST_HEAD = 1;
};

struct ProfileWithoutRxCapacity {
    using Limits = DefaultHttpLimits;
    static constexpr std::size_t MAX_CONNECTIONS = 1;
    static constexpr std::size_t MAX_PENDING_RESPONSES = 1;
    static constexpr std::size_t HEAD_CAPACITY = 1;
    static constexpr std::size_t GENERATOR_CHUNK = 1;
};

}  // namespace

TEST(ProfileConceptTest, TheLibraryProfilesSatisfyIt) {
    EXPECT_TRUE(HttpLimits<DefaultHttpLimits>);
    EXPECT_TRUE(HttpLimits<emb_http::P8Rp2350HttpLimits>);
    EXPECT_TRUE(HttpProfile<DefaultHttpProfile>);
    EXPECT_TRUE(HttpProfile<emb_http::P8Rp2350HttpProfile>);
}

TEST(ProfileConceptTest, RefusesALimitThatIsNotASize) {
    EXPECT_FALSE(HttpLimits<SignedMaxRequestLine>);
    EXPECT_FALSE(HttpLimits<SignedMaxMethod>);
    EXPECT_FALSE(HttpLimits<SignedMaxUri>);
    EXPECT_FALSE(HttpLimits<SignedMaxVersion>);
    EXPECT_FALSE(HttpLimits<SignedMaxHeaderLine>);
    EXPECT_FALSE(HttpLimits<SignedMaxHeaders>);
    EXPECT_FALSE(HttpLimits<SignedMaxRequestHead>);
    EXPECT_FALSE(HttpLimits<SignedMaxBufferedBody>);
    EXPECT_FALSE(HttpProfile<WithLimits<SignedMaxUri>>);
}

TEST(ProfileConceptTest, RefusesAProfileKnobThatIsNotASize) {
    EXPECT_FALSE(HttpProfile<SignedMaxConnections>);
    EXPECT_FALSE(HttpProfile<SignedMaxPendingResponses>);
    EXPECT_FALSE(HttpProfile<SignedHeadCapacity>);
    EXPECT_FALSE(HttpProfile<SignedGeneratorChunk>);
    EXPECT_FALSE(HttpProfile<SignedRxCapacity>);
    EXPECT_FALSE(HttpProfile<UnsignedOfAnotherWidth>);
}

TEST(ProfileConceptTest, RefusesAMissingKnob) {
    EXPECT_FALSE(HttpLimits<LimitsWithoutBodyCap>);
    EXPECT_FALSE(HttpProfile<ProfileWithoutRxCapacity>);
}
