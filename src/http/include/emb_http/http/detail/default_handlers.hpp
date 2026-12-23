// SPDX-License-Identifier: MIT
#pragma once

/// \file default_handlers.hpp
/// Internal welcome and 404 handlers.

#include "emb_http/http/message.hpp"

namespace emb_http::detail {

inline Disposition default_welcome_handler(const HttpRequestView& /*request*/,
                                           HttpResponse& res) {
    res.status_code = HttpResponse::STATUS_OK;
    // A literal well inside STATUS_TEXT_CAPACITY: cannot truncate.
    static_cast<void>(res.status_text.assign("OK"));
    // The body is set whether or not Content-Type fits.
    static_cast<void>(res.set_body_static(
        StaticBody::outliving_response("Welcome to emb-http"), "text/plain"));
    return Disposition::COMPLETE;
}

inline Disposition default_not_found_handler(const HttpRequestView& /*request*/,
                                             HttpResponse& res) {
    res.status_code = HttpResponse::STATUS_NOT_FOUND;
    // The literal fits STATUS_TEXT_CAPACITY, so assign() cannot truncate.
    static_cast<void>(res.status_text.assign("Not Found"));
    // The body is set whether or not Content-Type fits.
    static_cast<void>(res.set_body_static(
        StaticBody::outliving_response("404 - Not Found"), "text/plain"));
    return Disposition::COMPLETE;
}

}  // namespace emb_http::detail
