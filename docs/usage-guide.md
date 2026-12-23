# Using emb-http

This guide covers application setup, handlers, body storage and custom
transports. [Architecture](architecture.md) explains the implementation.

## Setting up

`HttpService` takes ownership of an `ITcpTransport`. A transport adapter
supplies one, usually through a factory of its own, and the application
registers routes and starts the service. The [quick start](../README.md#quick-start)
covers build inputs.

<!-- example: setting_up -->
```cpp
#include "emb_http/emb_http.hpp"

auto server = std::make_unique<emb_http::HttpService>(make_transport());
const bool routed = server->add_route(
    "GET", "/status",
    [](const emb_http::HttpRequestView&, emb_http::HttpResponse& res) {
        // "ok" is within the body cap, so there is no refusal to handle.
        static_cast<void>(res.set_body("ok"));
        return emb_http::Disposition::COMPLETE;
    });
if (!routed) { /* the method or pattern is too long */ }
if (!server->start(80)) { /* port bind failed */ }
```

Eight fixed connection slots can make `HttpService` too large for a small
stack, so allocate it rather than placing it on the stack. Construction,
registration and `start()` form the one-time initialisation budget; static and
generator requests allocate nothing afterwards (AR-1).

Transport callbacks drive the server after `start()`. How the application lets
the transport run is the adapter's contract: some adapters run on a network
stack's own context, and others expect the application to call a polling
function.

## Routes and handlers

<!-- example: routes -->
```cpp
if (!server->add_route("GET", "/exact", handler) ||     // exact match
    !server->add_route("GET", "/files/*", handler)) {   // trailing-* prefix match
    /* a method or pattern is too long */
}
server->set_default_handler(handler);             // "/" and empty URI
server->set_404_handler(handler);                 // everything else
```

A `GET` route also handles `HEAD`, with the body suppressed (NR-9). An
explicit `HEAD` route overrides that fallback. Registering a method and
pattern again replaces the handler. Exact matches take precedence over
wildcard matches.

A handler reads `HttpRequestView` and fills `HttpResponse`. It returns
`COMPLETE` to send now or `PENDING` to resolve later.

Request views last until handler return for `COMPLETE` or request resolution
for `PENDING`. The pooled `HttpResponse&` lasts only for the call. A deferring
handler must not keep it.

Handlers run on the transport's context, inside its callbacks. Keep them short
and never block. A handler with lengthy work should defer.

## Deferring a response

A handler waiting for storage, a sensor or another bus can return and answer
later:

<!-- example: deferring -->
```cpp
// Fills the response at completion time. A plain function pointer plus ctx,
// A capturing lambda cannot convert to ResponseFiller.
void fill_reading(void* ctx, emb_http::HttpResponse& res) {
    // A reading over the body cap gets the service's 500; this filler has
    // nothing shorter to send instead.
    static_cast<void>(res.set_body(static_cast<Reading*>(ctx)->json(),
                                   "application/json"));
}

void serve_readings(emb_http::HttpService& server, Reading& reading) {
    const bool routed = server.add_route(
        "GET", "/reading",
        [&reading](const emb_http::HttpRequestView& req,
                   emb_http::HttpResponse&) {
            reading.pending = req.request;  // keep only this
            reading.start();
            return emb_http::Disposition::PENDING;
        });
    if (!routed) { /* the method or pattern is too long */ }
}

// Later, from your main loop, another thread or core, or an interrupt handler
// where the adapter allows one, once the reading is in:
void reading_ready(emb_http::HttpService& server, Reading& reading) {
    // false means the request has gone: there is nothing to retry.
    static_cast<void>(
        server.respond(reading.pending, &fill_reading, &reading));
}
```

Retain `req.request` for completion. Do not retain `HttpResponse&`: its pool
entry is reused when the handler returns. The service invokes the filler
against a valid response only while the request is live. A `PENDING` handler
should write nothing to the response; its contents are discarded.

Deferred completion has these properties:

- A stale or duplicate `respond()` returns `false` without running the filler.
  Disconnect, timeout, `stop()` and a later request all make the old id inert.
- `respond()` records the completion and signals the transport. It makes no
  network-stack call. The transport builds and sends the response later, so
  publication is safe from any context the adapter permits.
- While deferred, buffered peer bytes hold the receive window closed. Further
  requests wait until completion.
- `MAX_PENDING_RESPONSES` limits deferred requests to four by default. A
  further `PENDING` receives 503 with `Connection: close`; inline handlers on
  other connections remain available (BR-12).
- A deferred request must be answered within `handler_ms`, default 10 s, or
  teardown increments `disconnect_timeout_handler`. Raise the timeout for longer
  work (TR-6).

## The three body modes

| Mode | API | Copies | When |
|---|---|---|---|
| Buffered | `set_body(string_view / span)` | body → response; the slot takes that buffer over | Small dynamic bodies, up to `MAX_BUFFERED_BODY`; a larger one is answered `500` (BR-14) |
| Static | `set_body_static(StaticBody)` | zero | Fixed strings, read-only pages |
| Generator | `set_body_generator(fn, ctx, length)`, or without `length` for a chunked/close-delimited body | producer fills scratch on demand | Arbitrarily large responses in bounded RAM; length-less for unknown sizes |

Every setter returns what it could not do, and is `[[nodiscard]]`:

- `set_body()` returns a `BodyResult`. `SET` is success.
  `CONTENT_TYPE_DROPPED` means the body was copied without its Content-Type.
  `REFUSED` means the body exceeds `MAX_COPIED_BODY`: nothing was copied, and
  the service answers the fixed 500 unless a later setter supplies a body that
  it accepts (BR-14).
- `set_body_static()`, `set_body_generator()` and `set_content_type()` return
  `false` when the Content-Type did not fit. The first two set the body either
  way.

A Content-Type is dropped when the header table is full or a header cap is too
short for it. Check the result where the headers or the type depend on data
from a request, and check for `REFUSED` where the size of a body has no bound.
Where neither can happen, discard the result with `static_cast<void>` and say
why.

Static body memory must outlive the response. Backpressure can delay reads
beyond handler return (AR-11). `StaticBody` has no implicit span or
string-view conversion:

<!-- example: static_body -->
```cpp
// Both bodies are sent either way, and both types fit the header caps.
static_cast<void>(res.set_body_static(
    emb_http::StaticBody::outliving_response("not found"), "text/plain"));
static_cast<void>(res.set_body_static(
    emb_http::StaticBody::outliving_response(read_only_page), "text/html"));
```

`outliving_response()` declares the lifetime. Literals, read-only pages and
static buffers qualify; stack and request storage do not. Use buffered mode for
short-lived storage. The factory records the claim but cannot prove it.

A generator must be a pure function of byte offset, without an internal
cursor. The writer owns the position and may request a range again after a
partial send:

<!-- example: generator -->
```cpp
std::size_t pattern(void* /*context*/, std::size_t offset, std::span<std::uint8_t> out) {
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<std::uint8_t>('A' + ((offset + i) % 26U));
    }
    return out.size();
}
void serve_pattern(emb_http::HttpResponse& res) {
    // The body is set either way, and the type fits the header caps.
    static_cast<void>(res.set_body_generator(
        pattern, nullptr, std::size_t{256} * 1024,
        "application/octet-stream"));
}
```

Returning zero before a known length is reached closes the connection with a
truncated response.

A generator without a declared length returns zero at end-of-body. HTTP/1.1
uses chunked framing; HTTP/1.0 uses socket close to delimit the raw body. The
pure-function contract also applies.

<!-- example: chunked_generator -->
```cpp
// The body is set either way, and the type fits the header caps.
static_cast<void>(res.set_body_generator(pattern_until_done, &state,
                                         "application/octet-stream"));
```

## Framing, keep-alive, timeouts

The service derives Content-Length or Transfer-Encoding from the body mode and
drops handler-set framing headers. An unchecked handler length could
desynchronise the next response on a persistent connection. Handler Connection
headers override version defaults (NR-2), but cannot override the request cap
or close-delimited framing. A forced close emits `Connection: close` and drops
handler persistence headers. Chunked responses retain keep-alive.

<!-- example: keep_alive -->
```cpp
server->set_keep_alive_config({.enabled = true,
                               .idle_timeout_seconds = 15,
                               .max_requests_per_connection = 16});
server->set_timeout_config({.header_ms = 5000,     // TR-1 slowloris window
                            .body_ms = 5000,       // TR-2 body progress
                            .write_ms = 10000,     // TR-4 write stall
                            .handler_ms = 10000}); // TR-6 deferred handler
```

Requests carrying `Expect: 100-continue` get the interim response
automatically once the head passes the limit checks (NR-5).

## Limits and errors

Boundary limits are compile-time policy (`DefaultHttpLimits`): 512 B URI,
322 B header line (64 B name + 256 B value + `: `, derived from the header
caps), 16 headers, 2,048 B head, 2,048 B buffered body. Requests
over a limit get the correct status (`414`/`431`/`413`), malformed requests
`400`, unsupported transfer codings `501`; always with `Connection: close`.
Chunked request bodies are decoded transparently; the handler sees the
assembled body either way.

Protocol conformance is enforced before dispatch (NR-1..NR-10): a request
with more than one `Host` header, or an HTTP/1.1 request without one, → `400`;
a well-formed but unsupported HTTP version (e.g. `HTTP/2.0`) → `505`; a control
character in a field value → `400`; an `Expect` other than `100-continue` →
`417`; `Transfer-Encoding` on an HTTP/1.0 request → `400`. Repeated header
names are combined into one comma-separated value before the handler sees
them. A request whose URI is registered only under other methods → `405` with
an `Allow` header listing them, rather than `404`.

## Observability

<!-- example: observability -->
```cpp
const auto& stats = server->statistics();   // OR-1 counter set
server->reset_statistics();
const std::size_t live = server->active_connections();
```

See `HttpService::Statistics` for the full counter list. The application
decides how to expose it.

## Benchmarking an adapter

`emb_http::bench` serves the benchmark routes on an `HttpService`, and
`tools/bench/bench.py` drives them over the network. The same routes and the
same quantities serve every adapter. Each adapter's values differ, so the
adapter keeps its own target values and baseline records. The driver reports
a check on an optional figure that the adapter omits as not applicable, and
fails a check whose required figure is absent or unreadable (AR-14, §11 of the
specification).

### Wiring the library into an adapter

1. Link `emb_http::bench`. It is not part of `emb_http::core`, so a firmware
   image that does not benchmark does not carry it.
2. Implement `emb_http::bench::IPlatform`. These members are pure virtual, so
   every adapter supplies them and the bench judges the same things on each:
   the uptime in milliseconds, a CPU burn of a number of microseconds, the
   reset of the adapter's resettable counters (which also restarts
   heap-growth tracking), the build identity (version, board, profile and
   build type, each at most `IPlatform::MAX_INFO_TEXT_BYTES` bytes), post-init
   heap growth (`heap_growth_measurable()` and
   `post_init_heap_growth_bytes()`), `transport_stats()` (whose
   `alloc_failures` is required), lock-hold timing, receive timing, and
   `lock_shared_state()` with `unlock_shared_state()`. A build that cannot
   measure a required figure says so and never reports zero: a build whose
   allocator cannot report heap growth, such as one under a sanitiser, returns
   false from `heap_growth_measurable()`, and a build that does not sample
   lock hold, as pico-http does in a release build, reports zero samples. The
   members with defaults may be left out, and the routes then omit the figure:
   free heap (return `std::nullopt` when the adapter cannot report it, never
   0), the pools and the `tcp` counters in `transport_stats()`, the
   transport's connection capacity and retransmission timeout, and
   adapter-specific
   `/info` entries (at most `IPlatform::MAX_INFO_PAIRS` of them, each key at
   most `IPlatform::MAX_INFO_KEY_BYTES` and each text value at most
   `IPlatform::MAX_INFO_TEXT_BYTES` bytes, none needing a JSON escape, so
   `/info` fits its 2048-byte buffer with every optional field present).
3. Construct a `Bench` over the service and the platform. It holds both by
   reference and registers handlers that refer to itself, so it stays at a
   fixed address for as long as the service serves.
4. Call `Bench::register_routes()` before `HttpService::start()`. It returns
   false if the service rejected a route.
5. Call `Bench::poll()` from the main loop, outside the transport's callbacks.
   It completes the `/heavy-deferred/<ms>` requests recorded since the last
   call. It burns the requested time outside the platform's lock, so network
   processing continues while the work runs. An adapter whose callbacks and main
   loop run in different contexts implements `lock_shared_state()` and
   `unlock_shared_state()` with its stack's lock; `poll()` takes it only around
   its access to the table. An adapter with one context implements them as
   empty functions.

The library includes no platform, SDK, network-stack or operating-system
header. Where the target has 4-byte pointers and the default header caps, it
also `static_assert`s the slot-layout figures of the specification's §3.1 and
§3.4, so a 32-bit adapter build fails until the tables move with a layout
change.

### What the routes report

An optional field the adapter does not supply is omitted from the response.
It is never written as zero, so the driver can tell "none" from a real zero.
A required figure is always reported. A build that cannot measure heap growth
says so with `post_init_heap_growth_measured` false and leaves the byte figure
out, and a build that does not sample lock hold reports zero samples; neither
is written as a measured zero.

| Route | Fields |
|---|---|
| `GET /stats` | The service counters, `post_init_heap_growth_measured`, `lock_hold_samples`, `lock_hold_within_500us`, `lock_hold_max_us`, `receive_samples`, `receive_within_1ms`, `receive_max_us`, `receive_total_within_1ms` and `receive_total_max_us` always; `post_init_heap_growth_bytes` when `post_init_heap_growth_measured` is true; `free_heap_bytes` when the platform supplies it |
| `GET /transport_stats` | `alloc_failures` always; the pools `rx_buffer_pool`, `tx_segment_pool`, `connection_pool` and `heap` (each `{avail, used, max, err}`) and `tcp` (`{xmit, recv, drop, memerr}`), each when the transport supplies it |
| `GET /info` | `version`, `board`, `profile`, `build_type`, `tx_ring_capacity`, `max_connections`, the keep-alive settings and `payload_max_bytes`; `transport_connection_capacity` and `retransmission_timeout_ms` when supplied; then the adapter's own entries |
| `GET /limits` | The compiled limits and the configured timeouts |
| `POST /stats/reset` | Resets the service's counters and calls the platform's reset; reports the connections open at the reset |

`/transport_stats` replaces an lwIP-specific statistics route. An adapter over
lwIP with `LWIP_STATS` maps its fields like this:

| lwIP | `/transport_stats` |
|---|---|
| `lwip_stats.mem` | `heap` |
| `lwip_stats.memp[MEMP_PBUF_POOL]` | `rx_buffer_pool` |
| `lwip_stats.memp[MEMP_TCP_SEG]` | `tx_segment_pool` |
| `lwip_stats.memp[MEMP_TCP_PCB]` | `connection_pool` |
| `lwip_stats.tcp` (`xmit`, `recv`, `drop`, `memerr`) | `tcp` |
| `MEMP_PBUF` (the pool for `PBUF_ROM` headers) | No neutral field. An adapter counts its `err` in `alloc_failures`, because no reported pool counts it |
| `MEMP_NUM_TCP_PCB` | `transport_connection_capacity` in `/info` |
| `LWIP_TCP_RTO_TIME` | `retransmission_timeout_ms` in `/info` |

`alloc_failures` is the failed allocations in the transport that no reported
pool's `err` already counts, so the bench, which judges `alloc_failures` and
each reported pool's `err` (except `connection_pool.err`, which a refused
connection raises by design), counts an allocation failure once. A transport
with other pools reports the ones it has. A transport with none, such as one
over operating-system sockets, reports `alloc_failures` and what else it can
count.

### Running the driver

`bench.py` uses only the Python standard library.

```sh
python3 tools/bench/bench.py --host 192.0.2.10
python3 tools/bench/bench.py --host 192.0.2.10 --tests t1,t3,t6
python3 tools/bench/bench.py --host 192.0.2.10 --tests t7 --duration 300
python3 tools/bench/bench.py --host 192.0.2.10 --baseline-dir <adapter>/baselines
```

Results print as a table and are saved to `results/bench-<timestamp>.json`
with `format_version` 2. All cases run by default except t7 (soak; set its
length with `--duration`), t14 (timeout precision), t17 (body-mode
comparison), t18 (copied-body heap mechanism) and t21 (abuse run).

A check on an optional field that the adapter omitted reports `not
applicable` in the table and the file. It neither passes nor fails, and the
exit status ignores it. Only these checks can be not applicable: the
free-heap plateau of t7, the `rx_buffer_pool` part of t22, t12's `tcp`
counters and t20's gap expectation (`retransmission_timeout_ms`). The
allocation checks of t7, t20 and t22 skip a pool the adapter omits and always
judge `alloc_failures`; they record `tcp.memerr` beside the verdict and do not
judge it. Every other figure is required. A required
figure that is absent, or a `/stats` or `/transport_stats` read that failed,
fails the check; it is never not applicable. A case that raises is logged with
its traceback and the run continues.

A required figure that a build cannot measure is recorded as `not measured` in
the table and the file. It is never a pass and never a failure, and the case's
other checks decide; a case with no other check, such as t15, records `not
measured`. An adapter that samples lock hold only in debug builds reports zero
samples in a release build, and t5 then records the lock hold as not measured
(AR-3). An adapter whose allocator cannot report heap growth, such as one
under a sanitiser, returns false from `heap_growth_measurable()`, `/stats`
then reports `post_init_heap_growth_measured` false and leaves out
`post_init_heap_growth_bytes`, and the heap checks of t7, t15, t18 and t21 are
recorded as not measured (AR-1). A zero receive-timing sample count fails t1.
A reply to a route the driver reads, `/info`, `/stats` or `/transport_stats`,
with any status but 200 is a failed read: the run stops when `/info` fails,
and a check that needs a failed read fails.

`--baseline-dir` names the adapter's baseline records, each named
`<board>-v<major>.<minor>-<profile>[-<variant>].json`. `<board>` and
`<profile>` are the values `/info` reports, unchanged, such as `pico2_w` and
`p8-rp2350`; the variant is `debug` for a Debug build, and there is none
otherwise. `<major>.<minor>` is the library release measured. The driver
compares the run with the matching file of the newest release, major and minor
compared as numbers, so `v0.10` is newer than `v0.9`. A name that differs in
any part does not match. With no match, or a directory that cannot be read, the
comparison is reported as unavailable with the expected name and the directory.
A baseline without `format_version` is version 1, and versions 1 and 2 compare
alike; any other version, or conditions that differ from the run's, is reported
as unavailable. Without the option there is no comparison. The comparison
records differences and never changes the exit status.

## Testing on the host

Inject `FakeTcpTransport` to exercise the service without a network:

<!-- example: host_testing -->
```cpp
#include "emb_http/testing/fake_tcp_transport.hpp"

auto transport = std::make_unique<emb_http::testing::FakeTcpTransport>();
auto* wire = transport.get();
emb_http::HttpService server(std::move(transport));
// The fake binds unless a test calls set_listen_result(false).
static_cast<void>(server.start(80));

auto id = wire->connect();                          // accept a connection
// Bytes from the peer. The request fits the receive window, so all of it arrives.
static_cast<void>(
    wire->deliver_text(id, "GET / HTTP/1.1\r\nHost: test\r\n\r\n"));
wire->deliver_ack(id, wire->send_inflight(id));     // peer "reads" (frees credit)
const std::string response = wire->sent_text(id);         // everything sent so far
```

The fake models the real transport's semantics: credit-based sends against a
configurable capacity (`set_send_capacity`) for backpressure tests, receive
window accounting, RST injection (`reset_peer`), peer close (`close_peer`),
and virtual time (`advance_time`) for exercising every timeout kind. The
service-level test suite (`tests/http/http_service_test.cpp`) is a working
reference for all of these patterns.

## Porting: a custom transport or profile

### A custom transport

A transport adapter implements `ITcpTransport` over a network stack and gives
it to `HttpService`. Transport adapters implement `ITcpTransport` in
their own repositories.

`TransportBase` provides generation-tagged slots (AR-4), deadlines (AR-7),
drain-close (TR-5) and deferred disconnect notification. Derive with a slot
type containing `close_pending` and implement four hooks:

<!-- example: porting_transport -->
```cpp
struct MySlot {
    bool close_pending = false;
    // ... whatever your stack needs per connection
};

class MyTransport
    : public emb_http::tcp::TransportBase<MySlot, emb_http::MAX_CONNECTIONS> {
 protected:
    [[nodiscard]] std::uint32_t clock_ms() const override;  // your clock
    [[nodiscard]] bool slot_drained(const MySlot& slot)
        const override;  // all bytes acked?
    void set_close_pending(MySlot& slot) override;
    void release_slot_resources(ConnectionId client, MySlot& slot,
                                emb_http::DisconnectReason reason) override;  // free, no callbacks

 public:
    [[nodiscard]] bool listen(std::uint16_t port) override;
    [[nodiscard]] std::size_t send(ConnectionId client,
                     std::span<const std::uint8_t> data) override;
    void consume(ConnectionId client, std::size_t bytes) override;
    void close_server() override;
};
```

The host tests check these transport contracts through `FakeTcpTransport`:

- `send()` never truncates silently (AR-5). Return how many bytes were
  accepted; the writer resumes the remainder on the next writable event.
  Report free ring space from `send_credit()` so a generator body can size its
  next fill to what will actually be accepted.
- Received bytes are acknowledged explicitly. Deliver bytes with
  `notify_receive()`, but reopen the receive window only when the service
  calls `consume()`. Unconsumed bytes must hold the window closed; that is
  the flow control.
- Every entry point that can reach application code opens a
  `CallbackScope`. This is what defers disconnect notification until the
  outermost callback unwinds, so a handler closing its own connection cannot
  re-enter the service while it still holds that connection's state. It
  includes whatever drives `notify_poll()`: `HttpService::process()` holds a
  reference to the connection across that call, and its stability argument is
  the deferral.
- Deferred responses are a transport capability (AR-9). A handler returning
  `Disposition::PENDING` is answered later, from the transport's own context.
  Override `signal_completion()` to ask for an `on_poll()` on a later turn of
  that context; or drive `notify_poll()` yourself, as `FakeTcpTransport` does.
  A transport that does neither still gets `true` back from `respond()`, and
  the response is simply never written: the connection hangs until the TR-6
  timeout. Override `lock_completions()`/`unlock_completions()` too wherever
  `respond()` can be called from another thread, core or interrupt handler, and give that lock the
  transport's whole lifetime; `HttpService::stop()` takes it after
  `close_server()`, and a service whose `listen()` failed takes it having never
  listened.

`is_open()` and the event-sink plumbing come from the base. `FakeTcpTransport`
is a complete worked example.

### A custom profile

A profile is a struct of compile-time sizes satisfying the `HttpProfile`
concept (`emb_http/config/profile.hpp`). Point
`EMB_HTTP_ACTIVE_PROFILE` at your own to retune every static allocation.
Each knob of the profile and of its limits policy is a
`static constexpr std::size_t`, so that a negative size cannot pass. Any other
type is refused, including `std::uint32_t` on the host and on the Cortex-M33
(AR-19):

<!-- example: porting_profile -->
```cpp
struct MyProfile {
    using Limits = emb_http::DefaultHttpLimits;   // or your own HttpLimits
    static constexpr std::size_t MAX_CONNECTIONS = emb_http::MAX_CONNECTIONS;
    static constexpr std::size_t MAX_PENDING_RESPONSES =
        emb_http::MAX_PENDING_RESPONSES;
    static constexpr std::size_t HEAD_CAPACITY = 1024;
    static constexpr std::size_t GENERATOR_CHUNK = 512;
    static constexpr std::size_t RX_CAPACITY = emb_http::ADVERTISED_RX_WINDOW;
};
```

Profile sizes have these checked constraints:

- `RX_CAPACITY` must be at least `ADVERTISED_RX_WINDOW`, or a full window would
  not fit in the assembly buffer and delivered bytes would be dropped.
  `HttpService` `static_assert`s this.
- `MAX_PENDING_RESPONSES` must be between 1 and `MAX_CONNECTIONS` (BR-12). Zero
  would refuse every deferral with `503`; a cap above the slot count is
  unreachable, because a connection can park at most one request.
- The buffer sizes must stay paired with the network stack's configuration. An
  adapter `static_assert`s that its stack's receive window, send buffer and
  segment size agree with `ADVERTISED_RX_WINDOW`, `TX_RING_CAPACITY` and
  `TCP_MSS_BYTES`, so changing one without the other fails the build instead
  of silently under-sizing. The adapter's specification lists its
  requirements.

Define profile macros for every translation unit including the headers. They
change object layout. The CMake profile option propagates them automatically;
a custom build must supply them everywhere. `HttpService` compares caller and
library sizes at construction and aborts on mismatch to prevent memory
corruption.

## Version constants

The advertised version equals the version that the build system holds, and this
repository's own suite checks that (EN-06.2). A consumer checks the constants
against the major version, and below 1.0 the minor version, that it was written
for. An incompatible build then fails at compile time and not at the first
changed interface:

<!-- example: version_check -->
```cpp
static_assert(emb_http::VERSION_MAJOR == 0 && emb_http::VERSION_MINOR == 1,
              "written against emb_http 0.1");
```

The literal is the consumer's statement of what it depends on. The version
macros of the build system are a compile definition on this repository's targets
and never reach a consumer.
