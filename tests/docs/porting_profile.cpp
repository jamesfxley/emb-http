// SPDX-License-Identifier: MIT
// The custom profile must satisfy the service sizing concept.
#include <cstddef>

#include "emb_http/config/profile.hpp"
#include "emb_http/config/sizing.hpp"

namespace doc_examples {
#include "porting_profile.inc"

static_assert(emb_http::HttpProfile<MyProfile>);
}  // namespace doc_examples
