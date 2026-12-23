// SPDX-License-Identifier: MIT
#include <cstddef>
#include <cstdint>
#include <span>

#include "emb_http/emb_http.hpp"

namespace doc_examples {
struct PatternState {
    std::size_t remaining = 0;
};

std::size_t pattern_until_done(void* ctx, std::size_t offset,
                               std::span<std::uint8_t> out);

void chunked_generator(emb_http::HTTPResponse& res, PatternState& state) {
#include "chunked_generator.inc"
}
}  // namespace doc_examples
