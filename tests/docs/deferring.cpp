// SPDX-License-Identifier: MIT
#include <emb_http/emb_http.hpp>
#include <string_view>

namespace doc_examples {
struct Reading {
    emb_http::RequestId pending{};
    void start();
    [[nodiscard]] std::string_view json() const;
};

#include "deferring.inc"
}  // namespace doc_examples
