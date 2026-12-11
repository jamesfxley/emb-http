# emb-http Technical Specification

**Status:** Normative.

Section and requirement numbers match pico-http's specification, so gaps in
the numbering are deliberate.

This specification defines the architecture, boundary-safety, timeout,
protocol-conformance and observability requirements for the emb-http portable
HTTP/1.1 server core. Every requirement has an ID (`AR`/`BR`/`TR`/`NR`/`OR`)
and is mapped to host tests in the traceability matrix (§12).
[architecture.md](architecture.md) describes the implementation. A requirement
that names a network stack, a hardware target or a measured figure belongs to
the transport adapter that has that stack or target.
Cryptographic layers (TLS/HTTPS) are out of scope (§1; server-side TLS: FW-3).

---

## 1. Scope and targets

| | |
|---|---|
| Scope | The portable core: HTTP parser, router, response writer, keep-alive and timeout policy, statistics, the `ITcpTransport` interface with its supporting classes, and the host test double |
| Transports | Any implementation of `ITcpTransport`. The core names no network stack and no operating-system network API. Transport adapters implement `ITcpTransport` in their own repositories; each owns the requirements that depend on its stack and target |
| Protocol | HTTP/1.1 server subset defined in §9; HTTP/1.0 clients supported |
| Out of scope | TLS/HTTPS (server-side TLS: FW-3); HTTP/2+; client-side HTTP; handler execution off the transport's context (AR-9's deferred-completion contract is written to admit it, but no executor is provided (FW-2)); wall-clock time |

Two named profiles parameterise the numeric limits:

- **Default**: 8 concurrent connections, a 2 KiB buffered body and a 2xMSS receive
  window. All §3 arithmetic uses this profile.
- **P8-RP2350**: 8 concurrent connections, larger buffers (§3.4).

All limits are compile-time constants, set by the profile `EMB_HTTP_ACTIVE_PROFILE`
names and by the `EMB_HTTP_*` header caps (§3.5) and MSS factors (§3.4), so downstream projects
can define their own profile; the two named profiles are the ones this project validates.

The public API in `namespace emb_http`, under the `emb_http/` header prefix,
follows
[EN-06.1](../infra/standard/engineering/06-release-and-versioning.md).

Three API contracts referenced throughout this document:

1. `set_body_generator` without a length argument emits
   `Transfer-Encoding: chunked` to HTTP/1.1 clients and close-delimited framing
   to HTTP/1.0 clients (NR-6); the generator signals end-of-body by returning 0.
2. `ITcpTransport::send_credit(ConnectionId)` reports transmit-ring free space
   (`SIZE_MAX` when the transport does not model a ring). The response writer
   clamps each generator fill to it, so no byte is generated that the ring then
   rejects (bounds generator re-invocation under backpressure).
3. A request handler returns `Disposition::COMPLETE` when it has filled the
   response, or `Disposition::PENDING` when it will resolve the request later via
   `HttpService::respond(RequestId, ResponseFiller, void*)` (AR-9). The
   `HTTPResponse&` a handler receives is library-owned and valid only for the
   duration of the call; a deferring handler keeps the `RequestId` instead and
   fills the response through the filler the service invokes at completion.

## 2. Assumptions

These facts drive the numbers below.

1. **One calling context per transport.** A transport calls the service from
   one context: a network stack's callback context or an application polling
   thread. `respond()` may be called from another thread, core or interrupt
   handler where the transport's completion lock allows it, but it only records
   the completion and signals the transport, which serialises and sends on its
   next turn like every other response (AR-9). The one piece of state shared
   across contexts is the per-slot completion record, guarded by that lock;
   everything else stays single-context.
2. **Time base.** A transport supplies a monotonic 1 ms clock as a 32-bit
   value. It wraps at 2³² ms ≈ 49.7 days, so all deadline arithmetic must be
   wrap-safe (signed-difference comparison, AR-7).
3. **Segment size.** The sizing constants assume a TCP maximum segment size of
   1,460 B (`TCP_MSS_BYTES`). An adapter binds its network stack's receive
   window, send buffer and segment size to `ADVERTISED_RX_WINDOW`,
   `TX_RING_CAPACITY` and `TCP_MSS_BYTES`.

## 3. Resource budgets

Storage is **init-time allocation**. `HttpService` and the transport are
constructed once, before `start()`, and hold every per-connection slot. AR-1
permits this; what it forbids is allocation on the steady-state paths
afterwards.

Sizes below are derived from the compile-time profile (`config/profile.hpp`,
`config/limits.hpp`, `config/sizing.hpp`); each is stated as the expression that
produces it so a profile change cannot leave the budget behind.

### 3.1 Per-connection slot

One slot of `HttpService` (AR-1, AR-4):

| Item | Expression | Default | Rationale |
|---|---|---:|---|
| Parsed header storage | `sizeof(HTTPHeaders)` | 5,380 B | 16 headers at 64 B names / 256 B values, plus the count. The storage is `FixedString`, so each entry is its capacity rounded up to the alignment plus a length word: 16 x (72 + 264) = 5,376 B of entries. The largest per-slot knob (§3.5). |
| Buffered request body | `Limits::MAX_BUFFERED_BODY` | 2,048 B | BR-5. A request with a larger body receives `413`; there is one body path and it is buffered. |
| Request-line storage | `sizeof(FixedString<MAX_METHOD + 1>) + sizeof(FixedString<MAX_URI + 1>) + sizeof(FixedString<MAX_VERSION + 1>)` | 568 B | BR-1. The caps are 16 / 512 / 16; the stored sizes are 24 / 520 / 24. |
| RX assembly buffer | `Profile::RX_CAPACITY` | 2,920 B | Must cover a full advertised window so no delivered byte is dropped (AR-6). |
| Serialised response head | `Profile::HEAD_CAPACITY` | 1,024 B | Status line and header section. A head over this is answered `500` and closed, never truncated (BR-13). |
| Parser and writer state | cursors, phase, keep-alive counters, and the slot's own padding | 676 B | The balance of `sizeof(Conn)` against the rows above, which is what makes the total the compiler's figure rather than a sum that can drift from it. |
| **Per-slot** | `HttpService::caller_binding().conn_size` | **12,616 B** | |
| **x `MAX_CONNECTIONS`** | | **98.6 KiB** | |

The figures in §3.1 and §3.4 assume a 32-bit target (4-byte length word and
alignment) with the 64 B / 256 B header caps; a 64-bit host's sizes differ.
This repository builds on a host only and does not verify them.
`HttpService::caller_binding().conn_size` reports the per-slot size of a
build, so the table moves with a layout change.

The transmit ring belongs to the transport's own slot, not to the service:

| Item | Expression | Both profiles |
|---|---|---:|
| TX ring | `TX_RING_CAPACITY` (`EMB_HTTP_TX_RING_MSS_FACTOR x MSS`) | 5,840 B |

A transport that sends from the ring without copying needs its bytes to stay
valid until the peer acknowledges them, so the ring's size bounds
per-connection in-flight data. It is 4xMSS, which an adapter pairs with its
stack's send buffer.

Response bodies are the one exception to fixed-capacity storage: `set_body`
copies the handler's bytes into one exact-sized heap buffer, which the slot takes
over rather than copies again (AR-1, AR-2), up to `MAX_BUFFERED_BODY` (BR-14). `set_body_static` and `set_body_generator` allocate nothing; the first takes a `StaticBody` rather than a bare span (AR-11).

Handlers are given an `HTTPResponse` from a service-level pool of
`MAX_PENDING_RESPONSES` objects, claimed at the start of a dispatch or a
deferred completion and released when that turn's response head has been
serialised — never held across a deferral (AR-9), because a deferring handler
does not keep the object. The pool is therefore sized by how many dispatch turns
can be live at once, not by how many requests are deferred. It is not one per
slot: an `HTTPResponse` carries a full `HTTPHeaders`, the dominant per-slot cost
(§3.5), so one per connection would add `MAX_CONNECTIONS x sizeof(HTTPResponse)`
~ 42 KiB to the init-time pool.

A released entry is reset, so it holds no body buffer between turns: the
connection slot takes a copied body over from the entry when the response
begins (AR-2), and an entry that kept a buffer would hold copied-body heap that
no connection owns.

### 3.4 P8-RP2350 profile

Raises the buffered body to 8,192 B (BR-5) and the receive window to 4xMSS (the TX
ring is 4xMSS in both profiles), for an adapter to pair with its stack's window and buffer pool. Header
caps, slot count and head capacity are unchanged from the default, giving a
per-slot 21,680 B and 169.4 KiB across eight slots — the same 676 B of parser
and writer state as the default, over a body of 8,192 B and a receive window of
5,840 B.

`P8Rp2350HttpProfile` (with `P8Rp2350HttpLimits`) carries the profile; select it
whole-build with `-DEMB_HTTP_PROFILE=p8-rp2350`, which defines
`EMB_HTTP_ACTIVE_PROFILE`, the buffer factors `EMB_HTTP_RX_WINDOW_MSS_FACTOR`
/ `EMB_HTTP_TX_RING_MSS_FACTOR`, and `EMB_HTTP_PROFILE_P8_RP2350` (which lets an
adapter select the matching stack values). `EMB_HTTP_PROFILE` accepts
`default` and `p8-rp2350`; any other value fails the configure. Those definitions are usage requirements of the
`emb_http::config` target, so a consumer compiles its own translation units
against the same layout as the library it links; a consumer compiled against
different values is detected when `HttpService` is constructed, which aborts.

### 3.5 Header-storage knob

Parsed header storage is the dominant per-slot cost. The caps are **64 B names /
256 B values** (BR-2), shared by both profiles; values beyond the cap are
rejected with `431`, never silently truncated (BR-7). Both are set with the
CMake cache variables `EMB_HTTP_MAX_HEADER_NAME` and
`EMB_HTTP_MAX_HEADER_VALUE`, which put the value on `emb_http::config` as a
usage requirement — they size storage the library and its consumers must agree
on, so a `-D` on a consumer's own target is a layout mismatch rather than an
override, and the `HttpService` constructor aborts on the `ProfileBinding`
mismatch (§3.4).

`Limits::MAX_HEADER_LINE` is derived from the two, so the enforced cap and the
advertised cap are the same number: raising the value cap raises what the parser
accepts rather than leaving storage no request can reach. `HttpService`
static_asserts the relation, so a downstream profile cannot set a line cap that
strands its own storage.

Each cap is the **usable length**, so a name or value of exactly that many
characters is stored whole and a caller may size a buffer against
`HTTPHeaders::MAX_HEADER_VALUE` and have the result fit. The underlying fixed
strings are declared one byte larger for their terminator. A rejected store
leaves the existing entry untouched and the header count unchanged — the
rejection and the storage never disagree.

## 4. Architecture requirements (AR)

| ID | Requirement |
|---|---|
| **AR-1** | **No post-init heap except copied bodies.** No heap allocation after `HttpService::start()` returns. Init-time allocation (route table, `std::function` wiring) is permitted and is budgeted separately from static RAM: it happens once, before `start()`, and is bounded by the route table the application declares. *Bounded exception:* copied-mode `set_body` allocates one exact-sized body vector per response; the connection slot takes it over when the response begins and frees it once the response is sent. A copied body over `MAX_BUFFERED_BODY` is never copied: `set_body` returns `BodyResult::REFUSED` before allocating and the service answers `500` (BR-14), and a body a handler reserves or writes directly is answered with the fixed `500` over the cap, or trimmed to its size when its capacity exceeds the cap, before the slot takes it. Live copied-body allocation is therefore at most one body per connection while a response is in flight — hard-bounded by `MAX_CONNECTIONS × MAX_BUFFERED_BODY` — and zero once the connections are idle; a handler that reserves or writes `body` directly allocates what it asks for while it runs. Static and generator bodies allocate zero. That copied bodies leave nothing behind once sent is asserted by host tests. Verified by a net-heap watermark — `emb_util::HeapWatermark` — and not by a per-allocation hook, so the measurable quantity is net growth, and an allocation freed before the sample is one it cannot see. |
| **AR-2** | **Copy budget, bounded per direction.** RX: every received byte is copied once from the transport's delivery into the slot's RX assembly buffer, which the parser reads; the request line and header bytes are copied through the parser's token scratch into the stored fields (§3.1), so a request view outlives the buffer's compaction (AR-9); a request body is copied once more into the parser's body buffer (BR-5); bytes not yet consumed are moved to the front of the assembly buffer as it drains; TX: the one copy is body→ring, for every body source: a static body is copied from its storage, a generator's output from its scratch. A transport sends from the ring without a further copy. Buffered mode adds, before that, `set_body`'s copy of the handler's bytes into its body buffer, which is the mode's purpose, and one exact-sized copy when a handler reserved that buffer past `MAX_BUFFERED_BODY` (AR-1); static and generator bodies make neither of those. Established by review of the RX and TX paths: no runtime copy counter exists. |
| **AR-4** | **Handle safety.** Public connection handles are `{slot index, generation}` integer IDs — never a network stack's own connection pointer. Operations on stale handles are inert while the slot generation differs. A slot's 16-bit generation repeats after 65,535 releases of that slot. |
| **AR-5** | **Backpressure, never truncation.** Response size is unbounded by memory: a resumable response writer fills the TX ring as the transport reports space through `on_writable`. A send is never silently dropped for want of room: `send()` returns the bytes it accepted, the writer keeps the remainder and resumes it on the next writable event, and each generator fill is clamped to `send_credit()`. How a transport sizes its writes to its network stack's queues is the adapter's requirement. |
| **AR-6** | **RX flow control.** Receive credit returns to the transport only for bytes the service has consumed: `consume()` is called for bytes the parser and handler have taken, never for bytes merely delivered. Unconsumed bytes close the receive window against the peer instead of being dropped, so a delivered byte is never silently lost. The exception is a connection that is closing, which consumes and discards what it receives. `Profile::RX_CAPACITY` covers `ADVERTISED_RX_WINDOW`, a `static_assert` in `HttpService`, so a window's worth of delivered bytes always fits the RX assembly buffer. A delivery that would overflow it anyway is discarded and counted in `rx_overflow_drops` (OR-1), which is a fault counter. A transport delivers at most `ADVERTISED_RX_WINDOW` unconsumed bytes per connection; how it turns credit into its network stack's window is the adapter's requirement. |
| **AR-7** | **Wrap-safe millisecond time base.** All deadlines use the transport's 32-bit millisecond clock with signed-difference comparison, correct across the 49.7-day wrap. |
| **AR-9** | **Deferred completion.** A handler may return `Disposition::PENDING` and resolve the request later via `respond(RequestId, ResponseFiller, void*)`. For the whole deferred window the request views (method, URI, headers, body) stay valid and the connection consumes no further pipelined request — buffered bytes hold the receive window closed against the peer exactly as they do behind a backpressured response (AR-6), so a deferring handler applies backpressure rather than accumulating work. The handler does **not** hold the response object across the window: it supplies a filler that the service invokes at completion time, and only if the request is still live, so a late completion cannot write into a recycled entry. `RequestId` is request-scoped — {generation-tagged connection id, request sequence} — so a completion arriving after the connection timed out, was reset, or was reclaimed by a server stop is inert (AR-4), and one arriving after that same connection has begun a later request cannot resolve that later request instead; a second `respond()` for the same request is likewise inert. `respond()` allocates nothing, makes no network-stack call and performs no send: it records the completion under the transport's completion lock, held only for the stores that publish or claim it, and signals the transport, which sends on its next turn. It is therefore safe from any context that lock admits, including another thread or core and, where the transport's lock is interrupt-safe, an interrupt handler. The deferred window is bounded by TR-6, the number of concurrent deferrals by BR-12. |
| **AR-11** | **A caller-owned body declares its lifetime in its type.** `set_body_static` takes a `StaticBody`, which only `StaticBody::outliving_response()` constructs, and whose name is the caller's assertion, written at the call site rather than made silently by a conversion. A `std::span` or `std::string_view` does not convert, so a view into `HTTPRequestView` cannot be served as a static body. That storage is the connection's parser buffer, recycled when the handler returns, and the writer re-reads a static body on every backpressure resume -- potentially long after that. |
| **AR-13** | **A boundary response is built without an `HTTPResponse`.** An `HTTPResponse` holds several KiB of headers, and a transport's receive callback can run on a small stack, such as an embedded target's default of 2,048 B. Every parse rejection that answers with a status (BR-1..BR-11) and every `503`, whether from the BR-12 deferral cap or from a response-entry shortage, is therefore written as a fixed head into the connection's response writer, with the reason phrase as a static body, and places no `HTTPResponse` in any frame on that path. A peer chooses when a rejection happens, so the frame size cannot depend on traffic. |

## 7. Boundary enforcement (BR)

Normative limits table. All boundary responses free the slot's buffers immediately,
include `Connection: close`, and close (or drain-close, TR-5) the connection.

The config column names where each limit is set. A profile supplies its own
`Limits` struct (§1) to change one; the two header caps additionally have CMake
cache variables, because they size storage the library and its consumers must
agree on and so cannot be set per-consumer.

| ID | Limit | Default | HTTP status | Config constant |
|---|---|---|---|---|
| BR-1 | Max request line (method + URI ≤ 512 B + version) | 576 B | `414` | `Limits::MAX_REQUEST_LINE` |
| BR-2 | Max single header line (64 name + 256 value + `: `) | 322 B | `431` | `Limits::MAX_HEADER_LINE`, derived from `EMB_HTTP_MAX_HEADER_NAME` and `EMB_HTTP_MAX_HEADER_VALUE` (CMake cache variables on `emb_http::config`) |
| BR-3 | Max header count | 16 | `431` | `Limits::MAX_HEADERS` |
| BR-4 | Max total request head | 2,048 B | `431` | `Limits::MAX_REQUEST_HEAD` |
| BR-5 | Max buffered body | 2,048 B | `413` | `Limits::MAX_BUFFERED_BODY` |
| BR-6 | Max concurrent connections | 8 | refused by the transport without an HTTP response | `emb_http::MAX_CONNECTIONS` |
| BR-7 | Header storage overflow (`HTTPHeaders::set` failure) | — | `431` — **never a silent drop or truncation** | — |
| BR-8 | Malformed syntax (method/version charset, request-line spacing, header framing, control chars in a field value) | — | `400` | — |
| BR-9 | `Transfer-Encoding` other than a lone `chunked` | — | `501`. A lone `chunked` is decoded per §9; never misparsed as a zero-length body. | — |
| BR-10 | More than one `Host` field line on any request, or none on an HTTP/1.1 request (RFC 9112 §3.2) | — | `400` | — |
| BR-11 | Well-formed but unsupported HTTP version (`HTTP/<DIGIT>.<DIGIT>` that is not 1.0/1.1, e.g. `HTTP/2.0`) | — | `505` (RFC 9110 §15.6.6); a token that is not HTTP-version syntax is `400` (BR-8) | — |
| BR-12 | Max concurrent deferred requests (AR-9) | 4 | `503` | `Profile::MAX_PENDING_RESPONSES` |
| BR-13 | Max serialised response head (status line and header section a handler builds) | 1,024 B | `500` with `Content-Length: 0` and `Connection: close`, the handler's head and body dropped; never truncated, never a silent close | `Profile::HEAD_CAPACITY` |
| BR-14 | Max copied response body (`set_body`), held in the slot until sent | 2,048 B | `set_body` copies nothing and sets `body_refused`; the service answers the same fixed `500` as BR-13, counted in `responses_refused`. A larger body is served static or generated | `Limits::MAX_BUFFERED_BODY` |

BR-12 is enforced where a handler returns `PENDING`, not on arrival: a request
whose handler answers inline is never counted against it, so a saturated
deferral cap cannot answer ordinary synchronous traffic with `503`. The cap's
`503` is a boundary response: a fixed head written straight into the
connection's response writer, with the reason phrase as a static body. It
builds no `HTTPResponse` (AR-13), so it needs no deferral slot, no heap and no
response on the callback stack. BR-12 is an overload condition rather than a
malformed request, so it is counted separately (`deferrals_refused`, OR-1) and
never in `parse_errors`.

## 8. Timing and timeout requirements (TR)

The transport enforces timeouts by scanning the slot deadlines from its own
context. The requirement is the precision, not the data structure. Each slot
holds exactly one `{deadline_ms, kind}` pair, recomputed on state transitions.
A transport that scans at least every 100 ms, or that sleeps until
`ms_until_next()` reports the nearest deadline, meets the precision below; a
deadline is late only by what the application spends outside the transport's
scan.

| ID | Timeout | Default | Precision | Purpose |
|---|---|---|---|---|
| TR-1 | Header completion (accept → head complete) | 5,000 ms | ± 200 ms | Slowloris defence |
| TR-2 | Body inter-progress (no forward progress while reading body) | 5,000 ms | ± 200 ms | Minimum-data-rate proxy |
| TR-3 | Keep-alive idle | 15,000 ms | ± 200 ms | Reclaims idle slots (configurable, existing API) |
| TR-4 | Write stall (no ACK progress while a response is pending) | 10,000 ms | ± 200 ms | Slow-reader bound |
| TR-5 | Drain-close linger | 2,000 ms | ± 200 ms | Replaces indefinite deferred close |
| TR-6 | Deferred handler completion (`PENDING` → `respond()`) | 10,000 ms | ± 200 ms | Bounds a handler that never resolves (AR-9) |

TR-6 expiry tears the connection down (reason `timeout_handler`) rather than
synthesizing a response: the handler still holds the response object, so writing
one would race it. The teardown bumps the connection generation, which is exactly
what makes the handler's eventual `respond()` inert (AR-4).

## 9. Protocol conformance (NR)

| ID | Requirement |
|---|---|
| NR-1 | Request-line parsing: exactly `METHOD SP URI SP VERSION CRLF`; method validated as an RFC 9110 token; overlong methods receive 400 because they overflow bounded token storage before dispatch (RFC 9112 §3 recommends 501); version parsed as `HTTP/<DIGIT>.<DIGIT>` — `1.0`/`1.1` accepted, other well-formed versions → `505` (BR-11), non-version tokens → `400` (BR-8). Exactly one empty line (CRLF) before the request-line is ignored (RFC 9112 §2.2); a second, or a bare LF, → `400`. |
| NR-2 | HTTP/1.0 vs 1.1 semantics: 1.1 default keep-alive, 1.0 default close, `Connection` header token parsing (case-insensitive, comma-separated). A response `Connection` header set by a handler overrides the version default; the per-connection request cap (`KeepAliveConfig::max_requests_per_connection`) and a framing decision that forces the connection closed both override the handler in turn — the cap bounds how long one peer holds a slot, so a handler must not be able to switch it off — and the emitted head carries the service's decision — a handler-set `Connection`/`Keep-Alive` on a response the service is closing is suppressed rather than echoed, so the head never announces persistence the server will not honour. |
| NR-3 | `Content-Length` hygiene: strict decimal parse with overflow check; duplicate or conflicting `Content-Length` headers → `400` (request-smuggling defence). `Content-Length` + `Transfer-Encoding` together → `400`. |
| NR-4 | `Transfer-Encoding` handling per BR-9: chunk-size hex parse with overflow bounds, trailers consumed and discarded, chunk extensions ignored (control octets in either → `400`). `Transfer-Encoding` on an HTTP/1.0 request is faulty framing → `400` (RFC 9112 §6.1). |
| NR-5 | `Expect: 100-continue`: send `100 Continue` when the declared body is within limits; otherwise respond `413` without reading the body. On HTTP/1.0 the 100-continue expectation is ignored and no 1xx is sent (RFC 9110 §10.1.1, §15.2). Any other expectation → `417` (RFC 9110 §10.1.1) — never silently ignored. |
| NR-6 | Response framing: every response carries an explicit `Content-Length`, or `Transfer-Encoding: chunked` for generator bodies of unknown length; HTTP/1.0 clients get length-delimited or close-delimited framing, never chunked. |
| NR-7 | `Host` enforcement (RFC 9112 §3.2): a request with more than one `Host` field line → `400`, whatever its version; an HTTP/1.1 request without `Host` → `400` (BR-10). An HTTP/1.0 request may omit `Host`. |
| NR-8 | Method dispatch: a request whose URI matches a registered route only under other methods → `405` with an `Allow` header listing those methods (RFC 9110 §15.5.6, §10.2.1); a URI with no registered route → `404`. |
| NR-9 | `HEAD` is supported wherever `GET` is (RFC 9110 §9.1): an explicit `HEAD` route wins; otherwise the `GET` handler runs and the response carries its header section — including `Content-Length` / `Transfer-Encoding` — with no body and, for chunked framing, no last-chunk (RFC 9110 §9.3.2). Body suppression applies to every response to a `HEAD` request. |
| NR-10 | Repeated header field names combine into one comma-separated value in received order (RFC 9110 §5.2); a combined value that overflows storage → `431` (BR-7), never a silent replacement or drop. |

## 10. Observability requirements (OR)

| ID | Requirement |
|---|---|
| OR-1 | **Normative counter set**: `accepts`, `refusals_slot_full`, disconnects by reason `disconnect_{peer_closed, peer_reset, aborted, timeout_header, timeout_body, timeout_idle, timeout_write, timeout_drain, timeout_handler, server_closed}`, with `disconnect_timeout` their timeout total, `requests_completed`, `parse_errors`, and by class `parse_errors_{400, 413, 414, 417, 431, 501, 505}`, `backpressure_events` (TX ring full), `rx_window_throttle_events` (receive window held closed against the peer — routine under load), `rx_overflow_drops` (delivered bytes discarded because the RX assembly buffer was full — a desynced stream, and unreachable while AR-6 holds), `slot_high_watermark`, `pending_dispatches` (handlers that returned `PENDING`), `pending_high_watermark`, `deferrals_refused` (a handler returned `PENDING` past the BR-12 cap and was answered `503`), `responses_refused` (a handler's response answered with the fixed `500` of BR-13 or BR-14), `bytes_in`, `bytes_out`. A fault counter is never folded into one that increments in normal operation: the two RX counters are separate because a drop buried in the throttle count cannot be observed, and `deferrals_refused` is separate from `pending_dispatches` for the same reason. `rx_window_throttle_events` covers both causes of a held-closed window — a response draining under backpressure and a parked deferral — because the counter names the effect on the peer, not the mechanism. |

## 12. Traceability matrix

Evidence is host tests, named by their CTest target: `emb_http_http_tests`,
`emb_http_tcp_tests`, `emb_http_util_tests`, `emb_http_testing_tests`, the
`emb_http_parser_fuzz` and `emb_http_service_fuzz` libFuzzer targets and the
CTest case `emb_http.StackUsage.BoundaryResponsesBuildNoHttpResponse`.
`emb_http_config_tests`, `emb_http_umbrella_tests` and the `consumer` gate
cases `default` and `p8-rp2350` run in the same suite and are cited by no row.
A transport adapter's own tests, and every measurement on a target, are the
adapter's evidence.

Requirement IDs are cited in the code and tests that implement and exercise
them; review checks these citations (EN-02.1).

| Req | Test(s) | Pass criterion |
|---|---|---|
| AR-1 | `emb_http_http_tests` — `SetBodyOverTheCapAllocatesNothing`, `ARefusedCopiedBodyIsFreedNotHeld`, `SpareBodyCapacityIsNotCarriedIntoTheSlot`, `ASentCopiedBodyIsNotHeldByTheSlot`, `ACopiedBodyStalledMidSendIsFreedWhenThePeerResets`, `StaticBodyAndGeneratorRoutesAllocateNothingAfterStart` | A rejected copied body allocates nothing, no slot holds more than `MAX_BUFFERED_BODY` in flight, and a sent or torn-down response leaves its slot holding nothing. Static and generator bodies allocate nothing: `emb_util::testing::AllocationGuard` counts zero allocations over steady-state turns of a static-body route and a generator route through the fake wire after `start()`. The test measures only after warm-up turns that let the fake wire's logs grow, so it detects an allocation on every turn but not a one-time or amortised one. |
| AR-2 | Review of the RX and TX paths | RX copies each byte from the transport's delivery into the assembly buffer, the head through the parser's scratch into its stored fields, and a body once more into the parser's body buffer; TX copies each body source once into the ring, buffered mode adding `set_body`'s copy (and the over-reserved trim). Review-only: no runtime counter exists |
| AR-4 | `emb_http_tcp_tests` — `SlotTableTest.StaleHandleAfterReuseDoesNotResolve`, `SlotTableTest.GenerationNeverIssuesZeroAcrossTheWrap`; `emb_http_http_tests` — `RespondAfterPeerResetIsInert` | Stale-handle/ABA tests: a generation mismatch resolves to no slot and the operation is inert. |
| AR-5 | `emb_http_http_tests` — `LargeResponseStreamsWithoutTruncationUnderBackpressure`, `GeneratorBodyStreamsLargeBodyBitExactUnderBackpressure`, `ChunkedResponseStreamsBitExactUnderBackpressure`, `PartiallyAcceptedContinueResumesWithoutCorruption`; `emb_http_util_tests` — `PartialAckThenRefillUsesFreedSpace` | A 256 KiB generator body streams bit-exact through a 512 B send capacity; a short send resumes on the writable event without corruption; the ring refills into space a partial acknowledgement freed. |
| AR-6 | `emb_http_http_tests` — `PipelinedBurstLargerThanTheWindowIsNeverDropped`, `ParkedDeferralWithBufferedBytesCountsAsWindowThrottle`; `emb_http_testing_tests` — `DeliverThrottlesByReceiveWindow` | A pipelined burst larger than the receive window is answered in full with `rx_overflow_drops` = 0 and `rx_window_throttle_events` > 0; bytes held behind a parked deferral count as throttling; the fake delivers no more than the window and reopens it only for the bytes `consume()` returns. `RX_CAPACITY >= ADVERTISED_RX_WINDOW` is a compile-time assertion in `HttpService`, `profile_binding_test.cpp` and `consumer_smoke.cxx`. |
| AR-7 | `emb_http_tcp_tests`, including `TimeReachedTest.CorrectAcrossThe32BitWrap` and `MsUntilNext*` | Deadline tests across the 2³² ms wrap boundary. `ms_until_next()` (an installed detail header, not public API) agrees with expiry across the wrap. |
| AR-9 | `emb_http_http_tests` — the `DeferredTest` and `PendingPoolTest` cases, `StopTakesTheCompletionLockAfterClosingTheServer` | View lifetime across the deferred window; pipelining held; stale and duplicate `respond()` inert. `respond()` performs no send itself and signals the transport. The completion lock is taken after `close_server()` and when `listen()` failed. |
| AR-11 | Compiler; `emb_http_http_tests` -- `ARequestViewCannotBecomeAStaticBody` | `set_body_static(request.body, ...)` does not compile: `cannot convert 'std::span<const unsigned char>' to 'emb_http::StaticBody'`. The test asserts the property the diagnostic rests on -- that neither a span nor a string view converts -- so a conversion added later fails there rather than silently restoring the trap. |
| AR-13 | CTest `emb_http.StackUsage.BoundaryResponsesBuildNoHttpResponse`; `emb_http_http_tests` -- `ABoundaryResponseHasAFixedHeadAndTheReasonAsBody` | GCC's `-fstack-usage` report for `http_service.cpp`, compiled for the host without sanitiser instrumentation, lists no function with a frame over 1,024 B, so neither `serialize_error` nor `serialize_service_unavailable` holds an `HTTPResponse`; every rejection still answers its status, `Connection: close` and reason-phrase body |
| BR-1..BR-11 | `emb_http_http_tests`; `emb_http_parser_fuzz`, `emb_http_service_fuzz` (bounded corpus run) | Each boundary returns the status and close semantics its row in the boundary table states. BR-2 (single header line), BR-4 (head total), BR-7 (header storage overflow) and BR-10 (`Host`) are the parser and headers suites'. BR-6 is the connection cap: `RefusalsCounterIncrementsWhenSlotsFull` fills every slot and the next connection is refused and counted. |
| BR-12 | `emb_http_http_tests` | Exhaustion → `503` + `Connection: close`; pool entry released on every teardown path |
| BR-13 | `emb_http_http_tests` — `OversizedResponseHeadYields500NotSilentClose`, `OversizedResponseHeadSendsOnlyTheFixed500` | A handler head over `HEAD_CAPACITY` yields exactly the fixed `500 Internal Server Error` head with `Content-Length: 0` and `Connection: close`, nothing of the handler's head or body follows, and the connection closes |
| BR-14 | `emb_http_http_tests` — `SetBodyOverTheCapAllocatesNothing`, `SetBodyAtTheCapIsCopiedAndClearsARefusal`, `CopiedBodyOverTheCapIsAnswered500`, `ARefusedCopiedBodyIsFreedNotHeld`, `CopiedBodyAtTheCapIsServed` | `set_body` over the cap leaves no buffer allocated and `body_refused` set; a copied body one byte over `MAX_BUFFERED_BODY` yields exactly the fixed `500` head, closes and counts `responses_refused`, and the live heap afterwards does not hold a rejected copied body; one of exactly `MAX_BUFFERED_BODY` is served whole through backpressure |
| TR-1 | `emb_http_http_tests` — `HeaderTimeoutClosesSlowlorisAndCountsIt`, `CompletedRequestClearsHeaderTimeout` | Bytes dripped in after accept do not reset the header window: the connection closes at the 5,000 ms deadline, counted as `disconnect_timeout_header`; a completed request replaces it with the idle deadline. |
| TR-2 | `emb_http_http_tests` — `BodyProgressTimeoutFiresWithinItsBand`, `BodyProgressTimeoutClosesStalledUpload` | Open at 4,800 ms and closed by 5,200 ms without body progress, counted as `disconnect_timeout_body`. |
| TR-3 | `emb_http_http_tests` — `IdleKeepAliveConnectionTimesOut`, `TheIdleTimeoutTheTransportIsToldFollowsTheConfig` | Idle close at the configured value: open at 14,000 ms and closed by 16,000 ms, counted as `disconnect_timeout_idle`; the transport is told the configured window. |
| TR-4 | `emb_http_http_tests` — `WriteStallTimeoutFiresWithinItsBand`, `WriteStallTimeoutClosesSlowReader` | Open at 9,800 ms and closed by 10,200 ms with no ACK progress, counted as `disconnect_timeout_write`. |
| TR-5 | `emb_http_http_tests` — `DrainCloseLingerFiresWithinItsBand`, `DrainCloseLingerTimeoutFires` | Open at 1,800 ms and closed by 2,200 ms with the response unacknowledged, counted as `disconnect_timeout_drain` and not `disconnect_server_closed`. |
| TR-6 | `emb_http_http_tests` — `RespondAfterHandlerTimeoutIsInert`, `HandlerDeadlineDoesNotFireBeforeItsWindow` | Deferred window bounded; expiry disconnects `timeout_handler` and makes the late `respond()` inert. |
| NR-1 | `emb_http_http_tests`: `RejectsMalformedRequestLines`, `IgnoresExactlyOneLeadingCrlf`, `VersionHandling`, `SegmentationIndependenceAcrossEverySplit` | Malformed lines and extra leading CRLF fail; well-formed unsupported versions produce 505; all splits agree. |
| NR-2 | `emb_http_http_tests`: `KeepAliveByDefaultOnHttp11`, `Http10DefaultsToClose`, `Http10ClosesUnlessTheRequestAsksToPersist`, `HeaderContainsTokenMatchesWholeListElements`, `ResponseConnectionHeaderOverridesTheVersionDefault`, `ConnectionCloseHeaderClosesSocket`, `RequestCapClosesDespiteAHandlerSetKeepAliveHeader` | Version defaults, explicit close and request cap decide persistence. |
| NR-3 | `emb_http_http_tests`: `ContentLengthHygiene`, `ContentLengthPlusTransferEncodingIsBadRequest` | Duplicate, invalid, overflowing and ambiguous lengths fail. |
| NR-4 | `emb_http_http_tests`: `DecodesChunkedAcrossEverySplit`, `TransferEncodingOnHttp10IsBadRequest`, `RejectsControlBytesInExtensionsAndTrailers` | Chunked decoding agrees at every split; invalid framing and controls fail. |
| NR-5 | `emb_http_http_tests`: `Http10IgnoresContinueExpectation`, `Expect100ContinueEmittedBeforeBody`, `UnknownExpectationReturns417` | HTTP/1.0 ignores 100-continue and delivers the body; 1.1 sends 100 before body; other expectations give 417. |
| NR-6 | `emb_http_http_tests`: `RoutesGetRequestToHandler`, `ChunkedGeneratorResponseRoundTrips`, `ChunkedDowngradesToCloseDelimitedForHttp10` | 1.1 chunked output decodes exactly; HTTP/1.0 closes to delimit unknown length. |
| NR-7 | `emb_http_http_tests`: `Http11RequiresExactlyOneHost`, `Http10RejectsMoreThanOneHost` | HTTP/1.1 missing or duplicate Host fails; HTTP/1.0 duplicate Host fails; HTTP/1.0 needs no Host. |
| NR-8 | `emb_http_http_tests`: `KnownUriWrongMethodReturns405WithAllow`, `UnknownRouteReturns404` | Known URI with wrong method gives 405 with Allow; unknown URI gives 404. |
| NR-9 | `emb_http_http_tests`: `HeadIsServedFromGetRouteWithoutBody`, `ExplicitHeadRouteWinsOverGetFallback`, `HeadOnChunkedRouteEmitsHeadersOnlyNoLastChunk` | HEAD suppresses every body and last-chunk; explicit HEAD wins. |
| NR-10 | `emb_http_http_tests`: `RepeatedHeaderFieldsCombineAsList`, `AddFailsWholeWhenCombinedValueOverflows`, `RepeatedHeaderValueOverflowIs431` | Repeated names combine in arrival order; overflow leaves stored headers unchanged and the parser returns `431`. |
| OR-1 | `emb_http_http_tests` — `PeerCloseAndTheTimeoutTotalAreCounted`, `ParseErrorClassCountersAreTracked`, `RefusalsCounterIncrementsWhenSlotsFull`, `LocalAbortIsCountedApartFromAPeerReset`, `TheCountersAccountForEveryConnection` and the `parse_errors_*` and `disconnect_timeout_*` assertions of the boundary and timeout cases | Each counter's delta matches the injected events, and every accepted connection is accounted for by exactly one disconnect reason once the slots are idle: `accepts` equals every disconnect reason plus `active_connections`, the timeout total its kinds and `parse_errors` its classes. |
