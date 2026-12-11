// SPDX-License-Identifier: MIT
#pragma once

/// \file emb_http.hpp
/// Umbrella header. It includes no platform transport; a transport adapter's
/// own headers supply its factory.

// The umbrella re-exports every module.
// IWYU pragma: begin_exports
#include "emb_http/http/headers.hpp"
#include "emb_http/http/http_service.hpp"
#include "emb_http/http/message.hpp"
#include "emb_http/http/route_table.hpp"
#include "emb_http/tcp/tcp_transport.hpp"

// IWYU pragma: end_exports

namespace emb_http {

// Semantic version of the library, mirroring project(emb_http VERSION ...).
/// Major version. Changes when a documented interface breaks.
inline constexpr int VERSION_MAJOR = 0;
/// Minor version. Changes when the interface grows compatibly.
inline constexpr int VERSION_MINOR = 1;
/// Patch version. Changes when behaviour is corrected within the interface.
inline constexpr int VERSION_PATCH = 0;

}  // namespace emb_http
