// SPDX-License-Identifier: MIT
#include <cstdint>
#include <span>

#include "emb_http/emb_http.hpp"

namespace doc_examples {
void static_body(emb_http::HTTPResponse& res,
                 std::span<const std::uint8_t> read_only_page) {
#include "static_body.inc"
}
}  // namespace doc_examples
