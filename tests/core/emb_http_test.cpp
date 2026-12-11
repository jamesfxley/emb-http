// SPDX-License-Identifier: MIT
// The umbrella header is checked by the analysis toolchain.
#include "emb_http/emb_http.hpp"

#include <gtest/gtest.h>

TEST(EmbHttp, VersionConstantsMatchTheBuildSystem) {
    EXPECT_EQ(emb_http::VERSION_MAJOR, EMB_HTTP_CMAKE_VERSION_MAJOR);
    EXPECT_EQ(emb_http::VERSION_MINOR, EMB_HTTP_CMAKE_VERSION_MINOR);
    EXPECT_EQ(emb_http::VERSION_PATCH, EMB_HTTP_CMAKE_VERSION_PATCH);
}
