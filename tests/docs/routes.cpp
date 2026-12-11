// SPDX-License-Identifier: MIT
#include <emb_http/emb_http.hpp>

namespace doc_examples {
void routes(emb_http::HttpService* server,
            const emb_http::RequestHandler& handler) {
#include "routes.inc"
}
}  // namespace doc_examples
