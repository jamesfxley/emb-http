// SPDX-License-Identifier: MIT
#include <emb_http/emb_http.hpp>
#include <memory>

namespace doc_examples {
// The adapter's factory. The examples are compiled and not linked.
std::unique_ptr<emb_http::ITcpTransport> make_transport();

void readme_quick_start() {
#include "readme_quick_start.inc"
}
}  // namespace doc_examples
