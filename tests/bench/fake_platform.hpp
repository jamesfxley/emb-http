// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "emb_http/bench/platform.hpp"

namespace emb_http::bench::testing {

/// A platform whose every answer a test sets and whose every call it records.
class FakePlatform : public IPlatform {
   public:
    std::uint32_t uptime = 0;
    BuildIdentity identity_value{.version = "1.2.3",
                                 .board = "board-x",
                                 .profile = "default",
                                 .build_type = "Debug"};
    std::optional<std::uint32_t> free_heap;
    bool heap_growth_measured = true;
    std::uint32_t heap_growth = 0;
    TransportStats transport;
    LockHoldStats lock_hold;
    ReceiveStats receive;
    std::optional<std::uint32_t> connection_capacity;
    std::optional<std::uint32_t> retransmission_timeout;
    std::vector<InfoPair> pairs;

    std::vector<std::uint32_t> burns_us;
    int resets = 0;
    int locks = 0;
    int unlocks = 0;

    [[nodiscard]] std::uint32_t uptime_ms() const override { return uptime; }

    void burn_cpu_us(std::uint32_t microseconds) override {
        burns_us.push_back(microseconds);
    }

    void reset_counters() override { ++resets; }

    [[nodiscard]] BuildIdentity identity() const override {
        return identity_value;
    }

    [[nodiscard]] std::optional<std::uint32_t> free_heap_bytes()
        const override {
        return free_heap;
    }

    [[nodiscard]] bool heap_growth_measurable() const override {
        return heap_growth_measured;
    }

    [[nodiscard]] std::uint32_t post_init_heap_growth_bytes() const override {
        return heap_growth;
    }

    [[nodiscard]] TransportStats transport_stats() const override {
        return transport;
    }

    [[nodiscard]] LockHoldStats lock_hold_stats() const override {
        return lock_hold;
    }

    [[nodiscard]] ReceiveStats receive_stats() const override {
        return receive;
    }

    [[nodiscard]] std::optional<std::uint32_t> transport_connection_capacity()
        const override {
        return connection_capacity;
    }

    [[nodiscard]] std::optional<std::uint32_t> retransmission_timeout_ms()
        const override {
        return retransmission_timeout;
    }

    [[nodiscard]] std::span<const InfoPair> info_pairs() const override {
        return pairs;
    }

    void lock_shared_state() override { ++locks; }

    void unlock_shared_state() override { ++unlocks; }
};

}  // namespace emb_http::bench::testing
