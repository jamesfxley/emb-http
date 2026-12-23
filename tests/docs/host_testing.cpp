// SPDX-License-Identifier: MIT
#include <memory>
#include <string>

#include "emb_http/emb_http.hpp"
#include "emb_http/testing/fake_tcp_transport.hpp"

namespace doc_examples {
void host_testing() {
#include "host_testing.inc"
    static_cast<void>(response);
}
}  // namespace doc_examples
