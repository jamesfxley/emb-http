// SPDX-License-Identifier: MIT
#include <memory>

#include "emb_http/emb_http.hpp"

namespace doc_examples {
// The adapter's factory. The examples are compiled and not linked.
std::unique_ptr<emb_http::ITcpTransport> make_transport();

void setting_up() {
#include "setting_up.inc"
}
}  // namespace doc_examples
