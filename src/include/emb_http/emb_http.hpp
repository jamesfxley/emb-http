// SPDX-License-Identifier: MIT
#pragma once

/// \file emb_http.hpp
/// Umbrella header: the version constants and each public header that compiles
/// in every build. It leaves out the benchmark headers (`bench/`), the test
/// support (`testing/`) and the implementation headers (`detail/`). It includes
/// no platform transport; a transport adapter's own headers supply its factory.

// IWYU pragma: begin_exports
#include "emb_http/config/limits.hpp"
#include "emb_http/config/profile.hpp"
#include "emb_http/config/sizing.hpp"
#include "emb_http/http/headers.hpp"
#include "emb_http/http/http_parser.hpp"
#include "emb_http/http/http_service.hpp"
#include "emb_http/http/message.hpp"
#include "emb_http/http/route_table.hpp"
#include "emb_http/tcp/connection_id.hpp"
#include "emb_http/tcp/tcp_transport.hpp"
#include "emb_http/tcp/transport_base.hpp"
#include "emb_http/util/tx_ring.hpp"

// IWYU pragma: end_exports

namespace emb_http {

// Semantic version of the library, mirroring project(emb_http VERSION ...).
/// Major version. Changes when a documented interface breaks.
inline constexpr int VERSION_MAJOR = 0;
/// Minor version. Changes when the interface grows compatibly.
inline constexpr int VERSION_MINOR = 1;
/// Patch version. Changes when behaviour is corrected within the interface.
inline constexpr int VERSION_PATCH = 1;

}  // namespace emb_http
