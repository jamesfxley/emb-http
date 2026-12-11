// SPDX-License-Identifier: MIT
// The selected profile must agree with the sizing constants.
#include <gtest/gtest.h>

#include "emb_http/config/profile.hpp"
#include "emb_http/config/sizing.hpp"

namespace {

static_assert(emb_http::HttpProfile<EMB_HTTP_ACTIVE_PROFILE>);

using SelectedProfile = EMB_HTTP_ACTIVE_PROFILE;

static_assert(SelectedProfile::RX_CAPACITY >= emb_http::ADVERTISED_RX_WINDOW,
              "RX assembly buffer must cover a full advertised window (AR-6)");

static_assert(SelectedProfile::MAX_CONNECTIONS == emb_http::MAX_CONNECTIONS,
              "profile slot count must match the transport's slot count");

// The deferral cap is service-wide. HttpService::MAX_PENDING states why it
// lies between one and the slot count (BR-12).
static_assert(SelectedProfile::MAX_PENDING_RESPONSES >= 1,
              "the deferred-response pool must hold at least one entry");
static_assert(SelectedProfile::MAX_PENDING_RESPONSES <=
                  SelectedProfile::MAX_CONNECTIONS,
              "the deferred-response pool cannot exceed the slot count");

TEST(ProfileBindingTest, SelectedProfileCoversTheAdvertisedWindow) {
    EXPECT_EQ(SelectedProfile::RX_CAPACITY, emb_http::ADVERTISED_RX_WINDOW);
}

TEST(ProfileBindingTest, ProfileSelectionIsInternallyConsistent) {
#ifdef EMB_HTTP_PROFILE_P8_RP2350
    EXPECT_EQ(emb_http::ADVERTISED_RX_WINDOW, 4U * emb_http::TCP_MSS_BYTES);
    EXPECT_EQ(SelectedProfile::Limits::MAX_BUFFERED_BODY, 8192U);
#else
    EXPECT_EQ(emb_http::ADVERTISED_RX_WINDOW, 2U * emb_http::TCP_MSS_BYTES);
    EXPECT_EQ(SelectedProfile::Limits::MAX_BUFFERED_BODY, 2048U);
#endif
}

}  // namespace
