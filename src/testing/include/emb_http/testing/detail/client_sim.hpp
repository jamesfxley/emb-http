// SPDX-License-Identifier: MIT
#pragma once

/// \file client_sim.hpp
/// The fake transport's record of one simulated peer.

#include <cstddef>

#include "emb_http/config/sizing.hpp"

namespace emb_http::testing::detail {

/// Default simulated TX capacity and RX window in bytes. TX is small enough
/// to exercise backpressure.
inline constexpr std::size_t DEFAULT_SIM_CAPACITY =
    2 * ::emb_http::TCP_MSS_BYTES;

/// Simulated peer state for one connection.
struct ClientSim {
    /// Bytes accepted by send() but not yet acknowledged by the peer.
    std::size_t inflight = 0;
    /// Bytes delivered to the service but not yet consume()d, which is what
    /// closes the simulated receive window.
    std::size_t rx_unacked = 0;
    /// Simulated transmit buffer size; inflight cannot exceed it.
    std::size_t send_capacity = DEFAULT_SIM_CAPACITY;
    /// Simulated receive window; rx_unacked cannot exceed it.
    std::size_t rx_window = DEFAULT_SIM_CAPACITY;
    /// close_client() was called and the slot is awaiting drain.
    bool close_pending = false;
};

}  // namespace emb_http::testing::detail
