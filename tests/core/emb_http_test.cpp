// SPDX-License-Identifier: MIT
// The umbrella compiles under analysis. Its version is checked against CMake.
#include "emb_http/emb_http.hpp"

#include <gtest/gtest.h>

// CMake supplies the expected version. Copying header literals would hide
// drift.
TEST(EmbHttp, VersionMatchesTheBuildSystem) {
    EXPECT_EQ(emb_http::VERSION_MAJOR, EMB_HTTP_CMAKE_VERSION_MAJOR);
    EXPECT_EQ(emb_http::VERSION_MINOR, EMB_HTTP_CMAKE_VERSION_MINOR);
    EXPECT_EQ(emb_http::VERSION_PATCH, EMB_HTTP_CMAKE_VERSION_PATCH);
}
