// SPDX-License-Identifier: MIT
#include <string_view>

#include "emb_http/emb_http.hpp"

namespace doc_examples {
struct Reading {
    emb_http::RequestId pending{};
    void start();
    [[nodiscard]] std::string_view json() const;
};

#include "deferring.inc"
}  // namespace doc_examples
