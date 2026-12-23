// SPDX-License-Identifier: MIT
#include <cstddef>

#include "emb_http/emb_http.hpp"

namespace doc_examples {
void observability(emb_http::HttpService* server) {
#include "observability.inc"
    static_cast<void>(stats);
    static_cast<void>(live);
}
}  // namespace doc_examples
