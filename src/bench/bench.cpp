// SPDX-License-Identifier: MIT
#include "emb_http/bench/bench.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <variant>

#include "emb_http/bench/detail/json_writer.hpp"
#include "emb_http/bench/platform.hpp"
#include "emb_http/config/profile.hpp"
#include "emb_http/config/sizing.hpp"
#include "emb_http/http/headers.hpp"
#include "emb_http/http/http_service.hpp"
#include "emb_http/http/message.hpp"
#include "emb_util/containers/fixed_string.hpp"

// The benchmark routes and the slot-layout checks (AR-14, AR-1, OR-2..OR-4).

namespace emb_http::bench {

namespace {

using detail::JsonWriter;

constexpr std::string_view PAYLOAD_PREFIX = "/payload/";
constexpr std::string_view STREAM_PREFIX = "/stream/";
constexpr std::string_view BENCH_STATIC_PREFIX = "/bench/static/";
constexpr std::string_view BENCH_BUFFERED_PREFIX = "/bench/buffered/";
constexpr std::string_view HEAVY_PREFIX = "/heavy/";
constexpr std::string_view HEAVY_DEFERRED_PREFIX = "/heavy-deferred/";
constexpr std::uint16_t STATUS_INTERNAL_SERVER_ERROR = 500;
constexpr std::string_view JSON_TYPE = "application/json";
constexpr std::string_view OCTET_TYPE = "application/octet-stream";
constexpr std::string_view TEXT_TYPE = "text/plain";

// Body bytes repeat the alphabet from the byte offset, so a resumed or
// compared response needs no state (AR-5).
constexpr std::uint32_t ALPHABET_LENGTH = 26;
constexpr std::uint32_t MICROSECONDS_PER_MILLISECOND = 1000;
constexpr std::uint32_t MILLISECONDS_PER_SECOND = 1000;

[[nodiscard]] constexpr std::uint8_t pattern_byte(std::size_t offset) {
    return static_cast<std::uint8_t>(
        'A' + static_cast<std::uint8_t>(offset % ALPHABET_LENGTH));
}

[[nodiscard]] constexpr std::array<std::uint8_t, Bench::BENCH_BODY_MAX>
make_bench_body() {
    std::array<std::uint8_t, Bench::BENCH_BODY_MAX> body{};
    for (std::size_t i = 0; i < body.size(); ++i) {
        body.at(i) = pattern_byte(i);
    }
    return body;
}

constexpr std::array<std::uint8_t, Bench::BENCH_BODY_MAX> BENCH_BODY =
    make_bench_body();

// Body bytes for /payload: the alphabet pattern at the given offset.
std::size_t payload_generator(void* /*ctx*/, std::size_t offset,
                              std::span<std::uint8_t> out) {
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = pattern_byte(offset + i);
    }
    return out.size();
}

// The context pointer carries the total length by value and is never
// dereferenced, so the route needs no per-request storage (NR-6).
std::size_t stream_generator(void* ctx, std::size_t offset,
                             std::span<std::uint8_t> out) {
    const auto total = std::bit_cast<std::uintptr_t>(ctx);
    if (offset >= total) {
        return 0;
    }
    const std::size_t n = std::min<std::size_t>(out.size(), total - offset);
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = pattern_byte(offset + i);
    }
    return n;
}

void fill_heavy_deferred(void* /*ctx*/, HttpResponse& res) {
    // As for every body set in this file: Content-Type is dropped only under
    // a header cap too short for it, and the driver judges a route by its
    // status and body.
    static_cast<void>(res.set_body_static(
        StaticBody::outliving_response("heavy"), TEXT_TYPE));
}

// The positive number after prefix, or zero when it is absent, malformed or
// above max.
[[nodiscard]] std::uint32_t parse_size(std::string_view uri,
                                       std::string_view prefix,
                                       std::uint32_t max) {
    const std::string_view digits = uri.substr(prefix.size());
    std::uint32_t value = 0;
    const auto [end, ec] =
        std::from_chars(digits.data(), digits.data() + digits.size(), value);
    if (ec != std::errc{} || end != digits.data() + digits.size() ||
        value == 0 || value > max) {
        return 0;
    }
    return value;
}

void bad_request(HttpResponse& res, std::string_view json) {
    res.status_code = HttpResponse::STATUS_BAD_REQUEST;
    // 11 characters into STATUS_TEXT_CAPACITY: cannot truncate.
    static_cast<void>(res.status_text.assign("Bad Request"));
    // A refused copy is answered with the service's fixed 500 (BR-14), and
    // a handler has nothing better to send.
    static_cast<void>(res.set_body(json, JSON_TYPE));
}

// The response for a document that did not fit the scratch buffer. The
// buffer is sized for the largest document, so this reports a defect.
void json_overflow(HttpResponse& res) {
    res.status_code = STATUS_INTERNAL_SERVER_ERROR;
    // 21 characters into STATUS_TEXT_CAPACITY: cannot truncate.
    static_cast<void>(res.status_text.assign("Internal Server Error"));
    // A profile too small for this body gets the service's fixed 500 (BR-14),
    // the same status.
    static_cast<void>(
        res.set_body(R"({"error":"bench buffer too small"})", JSON_TYPE));
}

void send_json(const JsonWriter& json, HttpResponse& res) {
    if (!json.ok()) {
        json_overflow(res);
        return;
    }
    // A document over the profile's cap is answered with the fixed 500, which
    // the driver reads as a failed request (BR-14).
    static_cast<void>(res.set_body(json.view(), JSON_TYPE));
}

void write_pool(JsonWriter& json, std::string_view key,
                const std::optional<PoolStats>& pool) {
    if (!pool) {
        return;
    }
    json.begin_object(key);
    json.number("avail", pool->avail);
    json.number("used", pool->used);
    json.number("max", pool->max);
    json.number("err", pool->err);
    json.end_object();
}

void write_optional(JsonWriter& json, std::string_view key,
                    const std::optional<std::uint32_t>& value) {
    if (value) {
        json.number(key, *value);
    }
}

void handle_payload(const HttpRequestView& req, HttpResponse& res) {
    const std::uint32_t requested =
        parse_size(req.uri, PAYLOAD_PREFIX, Bench::PAYLOAD_MAX_BYTES);
    if (requested == 0) {
        bad_request(res, R"({"error":"size must be 1..262144"})");
        return;
    }
    // The body is set whether or not Content-Type fits.
    static_cast<void>(res.set_body_generator(payload_generator, nullptr,
                                             requested, OCTET_TYPE));
}

// The unknown-length route exercises chunked framing without per-response
// heap (NR-6).
void handle_stream(const HttpRequestView& req, HttpResponse& res) {
    const std::uint32_t requested =
        parse_size(req.uri, STREAM_PREFIX, Bench::PAYLOAD_MAX_BYTES);
    if (requested == 0) {
        bad_request(res, R"({"error":"size must be 1..262144"})");
        return;
    }
    // The body is set whether or not Content-Type fits.
    static_cast<void>(res.set_body_generator(
        stream_generator,
        std::bit_cast<void*>(static_cast<std::uintptr_t>(requested)),
        OCTET_TYPE));
}

// The two body modes use identical bytes to isolate copy cost in t17.
void handle_bench_static(const HttpRequestView& req, HttpResponse& res) {
    const std::uint32_t n =
        parse_size(req.uri, BENCH_STATIC_PREFIX,
                   static_cast<std::uint32_t>(Bench::BENCH_BODY_MAX));
    if (n == 0) {
        bad_request(res, R"({"error":"size must be 1..8192"})");
        return;
    }
    // The body is set whether or not Content-Type fits.
    static_cast<void>(res.set_body_static(
        StaticBody::outliving_response(
            std::span<const std::uint8_t>(BENCH_BODY.data(), n)),
        OCTET_TYPE));
}

void handle_bench_buffered(const HttpRequestView& req, HttpResponse& res) {
    const std::uint32_t n =
        parse_size(req.uri, BENCH_BUFFERED_PREFIX,
                   static_cast<std::uint32_t>(Bench::BENCH_BODY_MAX));
    if (n == 0) {
        bad_request(res, R"({"error":"size must be 1..8192"})");
        return;
    }
    if (n > HttpService::Limits::MAX_BUFFERED_BODY) {
        res.status_code = HttpResponse::STATUS_PAYLOAD_TOO_LARGE;
        // 17 characters into STATUS_TEXT_CAPACITY: cannot truncate.
        static_cast<void>(res.status_text.assign("Payload Too Large"));
        // A cap too small even for this gets the service's fixed 500
        // (BR-14).
        static_cast<void>(res.set_body(
            R"({"error":"over the buffered-body cap"})", JSON_TYPE));
        return;
    }
    // The size was checked against the cap above, so the copy is not refused,
    // and the route judges bytes, not Content-Type.
    static_cast<void>(res.set_body(
        std::span<const std::uint8_t>(BENCH_BODY.data(), n), OCTET_TYPE));
}

// The specification's slot-layout figures hold for 4-byte pointers and the
// default header caps (AR-14). A build of any other kind skips the
// checks, because its figures differ by design (AR-1).
namespace layout {
using ActiveProfile = EMB_HTTP_ACTIVE_PROFILE;
using Limits = ActiveProfile::Limits;
template <std::size_t N>
using Field = emb_util::FixedString<N>;

constexpr std::size_t POINTER_BYTES = 4;
constexpr std::size_t DEFAULT_HEADER_NAME = 64;
constexpr std::size_t DEFAULT_HEADER_VALUE = 256;
constexpr bool CHECKED = sizeof(void*) == POINTER_BYTES &&
                         HttpHeaders::MAX_HEADER_NAME == DEFAULT_HEADER_NAME &&
                         HttpHeaders::MAX_HEADER_VALUE == DEFAULT_HEADER_VALUE;

constexpr std::size_t HEADER_STORAGE_BYTES = 5380;
constexpr std::size_t REQUEST_LINE_BYTES = 568;
constexpr std::size_t DEFAULT_SLOT_BYTES = 12616;
constexpr std::size_t P8_SLOT_BYTES = 21680;
constexpr std::size_t TX_RING_BYTES = 5840;

static_assert(!CHECKED || sizeof(HttpHeaders) == HEADER_STORAGE_BYTES,
              "parsed header storage moved: update the per-slot table");
static_assert(!CHECKED || sizeof(Field<Limits::MAX_METHOD + 1>) +
                                  sizeof(Field<Limits::MAX_URI + 1>) +
                                  sizeof(Field<Limits::MAX_VERSION + 1>) ==
                              REQUEST_LINE_BYTES,
              "request-line storage moved: update the per-slot table");
static_assert(!CHECKED || !std::is_same_v<ActiveProfile, DefaultHttpProfile> ||
                  HttpService::caller_binding().conn_size == DEFAULT_SLOT_BYTES,
              "the default profile's slot moved: update the per-slot table");
static_assert(!CHECKED || !std::is_same_v<ActiveProfile, P8Rp2350HttpProfile> ||
                  HttpService::caller_binding().conn_size == P8_SLOT_BYTES,
              "the P8-RP2350 slot moved: update the P8-RP2350 profile section");
static_assert(!CHECKED || TX_RING_CAPACITY == TX_RING_BYTES,
              "the TX ring moved: update the transport-slot table");
}  // namespace layout

}  // namespace

bool Bench::register_routes() {
    bool ok = true;
    ok = service_.add_route(
             "GET", "/ping",
             [](const HttpRequestView&, HttpResponse& res) {
                 // The literal needs no copy before the ring (AR-2). The
                 // body is set whether or not Content-Type fits.
                 static_cast<void>(res.set_body_static(
                     StaticBody::outliving_response("pong"), TEXT_TYPE));
                 return Disposition::COMPLETE;
             }) &&
         ok;
    ok = service_.add_route("GET", "/payload/*",
                            [](const HttpRequestView& req, HttpResponse& res) {
                                handle_payload(req, res);
                                return Disposition::COMPLETE;
                            }) &&
         ok;
    // The paired routes compare synchronous and deferred work (AR-9).
    ok = service_.add_route(
             "GET", "/heavy/*",
             [this](const HttpRequestView& req, HttpResponse& res) {
                 handle_heavy(req, res);
                 return Disposition::COMPLETE;
             }) &&
         ok;
    ok = service_.add_route(
             "GET", "/heavy-deferred/*",
             [this](const HttpRequestView& req, HttpResponse& res) {
                 return handle_heavy_deferred(req, res);
             }) &&
         ok;
    ok = service_.add_route("GET", "/stream/*",
                            [](const HttpRequestView& req, HttpResponse& res) {
                                handle_stream(req, res);
                                return Disposition::COMPLETE;
                            }) &&
         ok;
    ok = service_.add_route("GET", "/bench/static/*",
                            [](const HttpRequestView& req, HttpResponse& res) {
                                handle_bench_static(req, res);
                                return Disposition::COMPLETE;
                            }) &&
         ok;
    ok = service_.add_route("GET", "/bench/buffered/*",
                            [](const HttpRequestView& req, HttpResponse& res) {
                                handle_bench_buffered(req, res);
                                return Disposition::COMPLETE;
                            }) &&
         ok;
    ok = service_.add_route(
             "POST", "/upload",
             [this](const HttpRequestView& req, HttpResponse& res) {
                 handle_upload(req, res);
                 return Disposition::COMPLETE;
             }) &&
         ok;
    ok = service_.add_route("GET", "/stats",
                            [this](const HttpRequestView&, HttpResponse& res) {
                                handle_stats(res);
                                return Disposition::COMPLETE;
                            }) &&
         ok;
    ok = service_.add_route("POST", "/stats/reset",
                            [this](const HttpRequestView&, HttpResponse& res) {
                                handle_stats_reset(res);
                                return Disposition::COMPLETE;
                            }) &&
         ok;
    ok = service_.add_route("GET", "/transport_stats",
                            [this](const HttpRequestView&, HttpResponse& res) {
                                handle_transport_stats(res);
                                return Disposition::COMPLETE;
                            }) &&
         ok;
    ok = service_.add_route("GET", "/info",
                            [this](const HttpRequestView&, HttpResponse& res) {
                                handle_info(res);
                                return Disposition::COMPLETE;
                            }) &&
         ok;
    ok = service_.add_route("GET", "/limits",
                            [this](const HttpRequestView&, HttpResponse& res) {
                                handle_limits(res);
                                return Disposition::COMPLETE;
                            }) &&
         ok;
    return ok;
}

void Bench::handle_upload(const HttpRequestView& req, HttpResponse& res) {
    std::uint32_t checksum = 0;
    for (const std::uint8_t byte : req.body) {
        checksum += byte;
    }
    JsonWriter json(scratch_);
    json.begin_object();
    json.number("received", req.body.size());
    json.number("checksum", checksum);
    json.end_object();
    send_json(json, res);
}

// The counters are served as JSON (OR-2). The service's counters and the
// platform's required figures are always present; free heap is present when
// the platform supplies it, and the heap-growth figure when the build can
// measure it.
void Bench::handle_stats(HttpResponse& res) {
    const HttpService::Statistics& stats = service_.statistics();
    JsonWriter json(scratch_);
    json.begin_object();
    json.number("uptime_ms", platform_.uptime_ms());
    write_optional(json, "free_heap_bytes", platform_.free_heap_bytes());
    // Heap growth is required. A build that cannot measure it says so and
    // leaves the figure out, so it is never read as a growth of zero.
    const bool growth_measured = platform_.heap_growth_measurable();
    json.flag("post_init_heap_growth_measured", growth_measured);
    if (growth_measured) {
        json.number("post_init_heap_growth_bytes",
                    platform_.post_init_heap_growth_bytes());
    }
    json.number("active_connections", service_.active_connections());
    json.number("slot_high_watermark", stats.slot_high_watermark);
    json.number("accepts", stats.accepts);
    json.number("refusals_slot_full", stats.refusals_slot_full);
    json.number("requests_completed", stats.requests_completed);
    json.number("parse_errors", stats.parse_errors);
    json.number("parse_errors_400", stats.parse_errors_400);
    json.number("parse_errors_413", stats.parse_errors_413);
    json.number("parse_errors_414", stats.parse_errors_414);
    json.number("parse_errors_417", stats.parse_errors_417);
    json.number("parse_errors_431", stats.parse_errors_431);
    json.number("parse_errors_501", stats.parse_errors_501);
    json.number("parse_errors_505", stats.parse_errors_505);
    json.number("disconnect_peer_closed", stats.disconnect_peer_closed);
    json.number("disconnect_peer_reset", stats.disconnect_peer_reset);
    json.number("disconnect_aborted", stats.disconnect_aborted);
    json.number("disconnect_timeout", stats.disconnect_timeout);
    json.number("disconnect_timeout_header", stats.disconnect_timeout_header);
    json.number("disconnect_timeout_body", stats.disconnect_timeout_body);
    json.number("disconnect_timeout_idle", stats.disconnect_timeout_idle);
    json.number("disconnect_timeout_write", stats.disconnect_timeout_write);
    json.number("disconnect_timeout_drain", stats.disconnect_timeout_drain);
    json.number("disconnect_timeout_handler", stats.disconnect_timeout_handler);
    json.number("disconnect_server_closed", stats.disconnect_server_closed);
    json.number("backpressure_events", stats.backpressure_events);
    json.number("rx_window_throttle_events", stats.rx_window_throttle_events);
    json.number("rx_overflow_drops", stats.rx_overflow_drops);
    json.number("pending_dispatches", stats.pending_dispatches);
    json.number("pending_high_watermark", stats.pending_high_watermark);
    json.number("deferrals_refused", stats.deferrals_refused);
    json.number("responses_refused", stats.responses_refused);
    json.number("pending_responses", service_.pending_responses());
    json.number("bytes_in", stats.bytes_in);
    json.number("bytes_out", stats.bytes_out);
    const LockHoldStats lock = platform_.lock_hold_stats();
    json.number("lock_hold_samples", lock.samples);
    json.number("lock_hold_within_500us", lock.within_500us);
    json.number("lock_hold_max_us", lock.max_us);
    const ReceiveStats receive = platform_.receive_stats();
    json.number("receive_samples", receive.samples);
    json.number("receive_within_1ms", receive.within_1ms);
    json.number("receive_max_us", receive.max_us);
    json.number("receive_total_within_1ms", receive.total_within_1ms);
    json.number("receive_total_max_us", receive.total_max_us);
    json.end_object();
    send_json(json, res);
}

// A field the transport does not supply is omitted, never written as zero.
void Bench::handle_transport_stats(HttpResponse& res) {
    const TransportStats stats = platform_.transport_stats();
    JsonWriter json(scratch_);
    json.begin_object();
    json.number("alloc_failures", stats.alloc_failures);
    write_pool(json, "rx_buffer_pool", stats.rx_buffer_pool);
    write_pool(json, "tx_segment_pool", stats.tx_segment_pool);
    write_pool(json, "connection_pool", stats.connection_pool);
    write_pool(json, "heap", stats.heap);
    if (stats.tcp) {
        json.begin_object("tcp");
        json.number("xmit", stats.tcp->xmit);
        json.number("recv", stats.tcp->recv);
        json.number("drop", stats.tcp->drop);
        json.number("memerr", stats.tcp->memerr);
        json.end_object();
    }
    json.end_object();
    send_json(json, res);
}

// Connections open at reset still contribute later disconnects, so the reply
// reports them (RR-4).
void Bench::handle_stats_reset(HttpResponse& res) {
    const std::size_t open = service_.active_connections();
    service_.reset_statistics();
    platform_.reset_counters();
    JsonWriter json(scratch_);
    json.begin_object();
    json.flag("ok", true);
    json.number("active_connections", open);
    json.end_object();
    send_json(json, res);
}

void Bench::handle_limits(HttpResponse& res) {
    using Limits = HttpService::Limits;
    const HttpService::TimeoutConfig& timeouts = service_.timeout_config();
    const HttpService::KeepAliveConfig& keep_alive =
        service_.keep_alive_config();
    JsonWriter json(scratch_);
    json.begin_object();
    json.number("max_request_line", Limits::MAX_REQUEST_LINE);
    json.number("max_method", Limits::MAX_METHOD);
    json.number("max_uri", Limits::MAX_URI);
    json.number("max_header_line", Limits::MAX_HEADER_LINE);
    json.number("max_headers", Limits::MAX_HEADERS);
    json.number("max_request_head", Limits::MAX_REQUEST_HEAD);
    json.number("max_buffered_body", Limits::MAX_BUFFERED_BODY);
    json.number("max_connections", HttpService::MAX_CONNECTIONS);
    json.number("max_pending_responses", HttpService::MAX_PENDING);
    json.number("head_capacity", EMB_HTTP_ACTIVE_PROFILE::HEAD_CAPACITY);
    json.number("timeout_header_ms", timeouts.header_ms);
    json.number("timeout_body_ms", timeouts.body_ms);
    json.number("timeout_idle_ms",
                static_cast<std::uint64_t>(keep_alive.idle_timeout_seconds) *
                    MILLISECONDS_PER_SECOND);
    json.number("timeout_write_ms", timeouts.write_ms);
    json.number("timeout_drain_ms", DRAIN_LINGER_MS);
    json.number("timeout_handler_ms", timeouts.handler_ms);
    json.end_object();
    send_json(json, res);
}

// The response identifies the build and profile (OR-4). The transport's own
// figures are present when it has them, and its adapter-specific pairs follow.
void Bench::handle_info(HttpResponse& res) {
    const HttpService::KeepAliveConfig& keep_alive =
        service_.keep_alive_config();
    const BuildIdentity identity = platform_.identity();
    JsonWriter json(scratch_);
    json.begin_object();
    json.text("version", identity.version);
    json.text("board", identity.board);
    json.text("profile", identity.profile);
    json.text("build_type", identity.build_type);
    json.number("tx_ring_capacity", TX_RING_CAPACITY);
    json.number("max_connections", HttpService::MAX_CONNECTIONS);
    write_optional(json, "transport_connection_capacity",
                   platform_.transport_connection_capacity());
    write_optional(json, "retransmission_timeout_ms",
                   platform_.retransmission_timeout_ms());
    json.flag("keep_alive_enabled", keep_alive.enabled);
    json.number("keep_alive_idle_timeout_s", keep_alive.idle_timeout_seconds);
    json.number("keep_alive_max_requests",
                keep_alive.max_requests_per_connection);
    json.number("payload_max_bytes", PAYLOAD_MAX_BYTES);
    for (const InfoPair& pair : platform_.info_pairs()) {
        if (const auto* number = std::get_if<std::uint32_t>(&pair.value)) {
            json.number(pair.key, *number);
        } else {
            json.text(pair.key, std::get<std::string_view>(pair.value));
        }
    }
    json.end_object();
    send_json(json, res);
}

// The synchronous work runs inside the transport's callback.
void Bench::handle_heavy(const HttpRequestView& req, HttpResponse& res) {
    const std::uint32_t ms = parse_size(req.uri, HEAVY_PREFIX, HEAVY_MAX_MS);
    if (ms == 0) {
        bad_request(res, R"({"error":"ms must be 1..1000"})");
        return;
    }
    platform_.burn_cpu_us(ms * MICROSECONDS_PER_MILLISECOND);
    // The body is set whether or not Content-Type fits.
    static_cast<void>(res.set_body_static(
        StaticBody::outliving_response("heavy"), TEXT_TYPE));
}

// The callback returns before poll() burns the time (AR-9).
Disposition Bench::handle_heavy_deferred(const HttpRequestView& req,
                                         HttpResponse& res) {
    const std::uint32_t ms =
        parse_size(req.uri, HEAVY_DEFERRED_PREFIX, HEAVY_MAX_MS);
    if (ms == 0) {
        bad_request(res, R"({"error":"ms must be 1..1000"})");
        return Disposition::COMPLETE;
    }
    for (DeferredWork& work : deferred_) {
        if (work.held) {
            continue;
        }
        work.id = req.request;
        work.burn_ms = ms;
        work.held = true;
        // The pending response is discarded; the completion filler supplies
        // its body.
        return Disposition::PENDING;
    }
    // An occupied work table falls back to an inline response instead of
    // another deferral (BR-12).
    platform_.burn_cpu_us(ms * MICROSECONDS_PER_MILLISECOND);
    // The body is set whether or not Content-Type fits.
    static_cast<void>(res.set_body_static(
        StaticBody::outliving_response("heavy"), TEXT_TYPE));
    return Disposition::COMPLETE;
}

// The lock protects the table from transport callbacks. The burn runs outside
// it to keep network processing active. The id and duration are copied before
// the table entry is released, so a replacement cannot misdirect a reply and
// strand the original request until it times out (TR-6).
void Bench::poll() {
    for (DeferredWork& work : deferred_) {
        RequestId id{};
        std::uint32_t burn_ms = 0;
        platform_.lock_shared_state();
        const bool claimed = work.held;
        if (claimed) {
            id = work.id;
            burn_ms = work.burn_ms;
        }
        platform_.unlock_shared_state();
        if (!claimed) {
            continue;
        }

        platform_.burn_cpu_us(burn_ms * MICROSECONDS_PER_MILLISECOND);

        platform_.lock_shared_state();
        work.held = false;
        platform_.unlock_shared_state();

        // A request can expire while work runs. A false result needs no
        // recovery and the filler does not run (AR-9).
        static_cast<void>(service_.respond(id, &fill_heavy_deferred, nullptr));
    }
}

}  // namespace emb_http::bench
