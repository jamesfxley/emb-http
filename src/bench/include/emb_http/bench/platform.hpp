// SPDX-License-Identifier: MIT
#pragma once

/// \file platform.hpp
/// What a transport adapter supplies to the benchmark routes (AR-14). The
/// interface names no platform, SDK, network stack or operating-system type.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>

namespace emb_http::bench {

/// Counters of one transport pool, such as a buffer pool or a heap. Every
/// field is a count of the pool's own units.
struct PoolStats {
    /// Units the pool holds in total.
    std::uint32_t avail = 0;
    /// Units in use now.
    std::uint32_t used = 0;
    /// Most units in use at once since the transport started.
    std::uint32_t max = 0;
    /// Failed allocations from the pool.
    std::uint32_t err = 0;
};

/// Protocol counters of the transport's TCP layer.
struct TcpCounters {
    /// Segments transmitted.
    std::uint32_t xmit = 0;
    /// Segments received.
    std::uint32_t recv = 0;
    /// Segments dropped.
    std::uint32_t drop = 0;
    /// Memory errors, including writes refused because a send queue was full.
    /// The bench records this figure and does not judge it.
    std::uint32_t memerr = 0;
};

/// The `GET /transport_stats` field set. `alloc_failures` is required of
/// every adapter. Every other field is optional: a field the transport cannot
/// supply stays empty and the route omits it, and a field is never filled with
/// zero to stand for "unknown".
struct TransportStats {
    /// Failed allocations in the transport that no reported pool's `err`
    /// already counts, so the bench, which judges this count and each
    /// reported pool's `err`, counts an allocation failure once.
    std::uint32_t alloc_failures = 0;
    /// The pool that holds received data before the service consumes it.
    std::optional<PoolStats> rx_buffer_pool;
    /// The pool that holds transmitted segments until they are acknowledged.
    std::optional<PoolStats> tx_segment_pool;
    /// The pool that holds one record per connection.
    std::optional<PoolStats> connection_pool;
    /// The transport's general-purpose heap.
    std::optional<PoolStats> heap;
    /// The TCP layer's protocol counters.
    std::optional<TcpCounters> tcp;
};

/// How long the transport held its shared-state lock in each sample (AR-3,
/// AR-9). A build that does not sample reports zero samples.
struct LockHoldStats {
    /// Holds sampled since the last reset.
    std::uint32_t samples = 0;
    /// Samples that lasted at most 500 microseconds.
    std::uint32_t within_500us = 0;
    /// Longest sampled hold, in microseconds.
    std::uint32_t max_us = 0;
};

/// How long the transport spent on each receive callback (AR-3). An adapter
/// that has seen no callback reports zero samples.
struct ReceiveStats {
    /// Receive callbacks sampled since the last reset.
    std::uint32_t samples = 0;
    /// Samples whose processing, up to the first send, lasted at most 1 ms.
    std::uint32_t within_1ms = 0;
    /// Longest processing time, in microseconds.
    std::uint32_t max_us = 0;
    /// Samples whose whole callback, including the hand-off to the network
    /// hardware, lasted at most 1 ms.
    std::uint32_t total_within_1ms = 0;
    /// Longest whole callback, in microseconds.
    std::uint32_t total_max_us = 0;
};

/// What identifies the build under test in `GET /info`. The views must stay
/// valid for the lifetime of the platform. Each is at most
/// IPlatform::MAX_INFO_TEXT_BYTES bytes.
struct BuildIdentity {
    /// Release version of the adapter.
    std::string_view version;
    /// Board or host the adapter runs on.
    std::string_view board;
    /// Sizing profile name.
    std::string_view profile;
    /// Build type, such as Debug or Release.
    std::string_view build_type;
};

/// One adapter-specific entry for `GET /info`. A number is written as a JSON
/// number and text as a JSON string.
struct InfoPair {
    /// JSON key.
    std::string_view key;
    /// Value. The text view must stay valid for the lifetime of the platform.
    std::variant<std::uint32_t, std::string_view> value;
};

/// The adapter side of the benchmark library. Heap growth, receive timing,
/// lock-hold timing and the transport's allocation failures are required of
/// every adapter, so the bench judges the same things on each. Only the
/// figures that std::optional carries may be absent: the members that return
/// std::optional, an empty info_pairs() span and the optional members of
/// TransportStats. The routes then omit the figure (RR-6, PR-9). A required
/// figure that a build cannot measure is not absent. Heap growth says so
/// through heap_growth_measurable() and lock hold through zero samples, and
/// the driver records each as not measured, never as a pass (AR-1, AR-3).
///
/// Every member except lock_shared_state() and unlock_shared_state() runs on
/// the transport's context, inside a request handler, unless it says
/// otherwise.
class IPlatform {
   public:
    IPlatform() = default;
    virtual ~IPlatform() = default;

    IPlatform(const IPlatform&) = delete;
    IPlatform& operator=(const IPlatform&) = delete;
    IPlatform(IPlatform&&) = delete;
    IPlatform& operator=(IPlatform&&) = delete;

    /// Milliseconds since the adapter started.
    [[nodiscard]] virtual std::uint32_t uptime_ms() const = 0;

    /// Burn the CPU for the given number of microseconds without yielding to
    /// the network stack. It may run on the transport's context or on the
    /// caller of Bench::poll().
    virtual void burn_cpu_us(std::uint32_t microseconds) = 0;

    /// Zero the counters that `GET /stats` and `GET /transport_stats` report
    /// as per-run figures, and restart heap-growth tracking from now. Called
    /// by `POST /stats/reset` after the service's own counters are reset.
    /// Counters that count since boot are not reset.
    virtual void reset_counters() = 0;

    /// The build identity for `GET /info`.
    [[nodiscard]] virtual BuildIdentity identity() const = 0;

    /// Free heap in bytes, when the adapter has such a figure. An adapter
    /// that cannot report it, or a build whose allocator cannot, such as one
    /// under a sanitiser, returns std::nullopt and never 0.
    [[nodiscard]] virtual std::optional<std::uint32_t> free_heap_bytes() const {
        return std::nullopt;
    }

    /// Whether this build can measure post-init heap growth. A build whose
    /// allocator cannot, such as one under a sanitiser, returns false. That
    /// is neither a growth of 0 nor an omitted optional figure: `GET /stats`
    /// reports `post_init_heap_growth_measured` false and leaves
    /// `post_init_heap_growth_bytes` out, and the driver records the heap
    /// checks as not measured, which is never a pass (AR-1, AR-14).
    [[nodiscard]] virtual bool heap_growth_measurable() const = 0;

    /// Heap growth in bytes since tracking was last armed, after the service
    /// started (AR-1). Called only when heap_growth_measurable() returns
    /// true; the value is otherwise not reported.
    [[nodiscard]] virtual std::uint32_t post_init_heap_growth_bytes() const = 0;

    /// The transport's failed allocations and the pools and counters it
    /// supplies (RR-4, RR-6).
    [[nodiscard]] virtual TransportStats transport_stats() const = 0;

    /// Lock-hold timing (AR-3). A build that does not sample returns zero
    /// samples, which the driver records as not measured and never as a
    /// pass.
    [[nodiscard]] virtual LockHoldStats lock_hold_stats() const = 0;

    /// Receive-callback timing (AR-3).
    [[nodiscard]] virtual ReceiveStats receive_stats() const = 0;

    /// Connections the transport can hold, which can exceed the service's
    /// slot count, when it has such a limit.
    [[nodiscard]] virtual std::optional<std::uint32_t>
    transport_connection_capacity() const {
        return std::nullopt;
    }

    /// The transport's initial retransmission timeout in milliseconds, when
    /// it has one. The bench driver derives the longest acceptable gap
    /// between received bytes from it.
    [[nodiscard]] virtual std::optional<std::uint32_t>
    retransmission_timeout_ms() const {
        return std::nullopt;
    }

    /// Adapter-specific entries for `GET /info`. The span and its views must
    /// stay valid for the lifetime of the platform. At most MAX_INFO_PAIRS
    /// entries, each key at most MAX_INFO_KEY_BYTES bytes and each text value
    /// at most MAX_INFO_TEXT_BYTES bytes, none needing a JSON escape, so
    /// `GET /info` fits its buffer with every optional field present. A
    /// document that does not fit makes the route answer 500.
    [[nodiscard]] virtual std::span<const InfoPair> info_pairs() const {
        return {};
    }

    /// Take whatever lock the adapter's stack needs to serialise Bench::poll()
    /// against transport callbacks. Bench::poll() takes it around its access
    /// to the deferred-work table and never around a CPU burn, so network
    /// processing continues while work runs. An adapter whose callbacks and
    /// main loop share one context implements it as an empty function. Called
    /// from the caller of Bench::poll().
    virtual void lock_shared_state() = 0;

    /// Release what lock_shared_state() took.
    virtual void unlock_shared_state() = 0;

    /// Most entries info_pairs() returns.
    static constexpr std::size_t MAX_INFO_PAIRS = 4;
    /// Longest info_pairs() key, in bytes.
    static constexpr std::size_t MAX_INFO_KEY_BYTES = 24;
    /// Longest info_pairs() text value, in bytes.
    static constexpr std::size_t MAX_INFO_TEXT_BYTES = 32;
};

}  // namespace emb_http::bench
