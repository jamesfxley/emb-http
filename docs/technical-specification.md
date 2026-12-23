# emb-http Technical Specification

**Status:** Normative.

Section and requirement numbers match pico-http's specification, so gaps in
the numbering are deliberate.

This specification defines the architecture, boundary-safety, timeout,
protocol-conformance and observability requirements for the emb-http portable
HTTP/1.1 server core. Every requirement has an ID
(`AR`/`PR`/`RR`/`BR`/`TR`/`NR`/`OR`) and is mapped to host tests, build checks
or bench cases in the traceability matrix (§12).
[architecture.md](architecture.md) describes the implementation. A requirement
that names a network stack, or behaviour on a hardware target, belongs to the
transport adapter that has that stack or target; AR-15 names a core as a build
target only. This specification defines what each measured figure is and
which bench case measures it (§5, §6, §11). The bench
fixes, for every adapter, the 99 % share and the 1 ms budget of receive
processing (PR-2) and the 99 % share and the 500 µs budget of lock holds
(AR-3). An adapter's specification states
the target value of every other figure, such as a throughput or latency target
(PR-1, PR-3 to PR-7), and its records state the measured result.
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
   `HttpResponse&` a handler receives is library-owned and valid only for the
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
| Parsed header storage | `sizeof(HttpHeaders)` | 5,380 B | 16 headers at 64 B names / 256 B values, plus the count. The storage is `FixedString`, so each entry is its capacity rounded up to the alignment plus a length word: 16 x (72 + 264) = 5,376 B of entries. The largest per-slot knob (§3.5). |
| Buffered request body | `Limits::MAX_BUFFERED_BODY` | 2,048 B | BR-5. A request with a larger body receives `413`; there is one body path and it is buffered. |
| Request-line storage | `sizeof(FixedString<MAX_METHOD + 1>) + sizeof(FixedString<MAX_URI + 1>) + sizeof(FixedString<MAX_VERSION + 1>)` | 568 B | BR-1. The caps are 16 / 512 / 16; the stored sizes are 24 / 520 / 24. |
| RX assembly buffer | `Profile::RX_CAPACITY` | 2,920 B | Must cover a full advertised window so no delivered byte is dropped (AR-6). |
| Serialised response head | `Profile::HEAD_CAPACITY` | 1,024 B | Status line and header section. A head over this is answered `500` and closed, never truncated (BR-13). |
| Parser and writer state | cursors, phase, keep-alive counters, and the slot's own padding | 676 B | The balance of `sizeof(Conn)` against the rows above, which is what makes the total the compiler's figure rather than a sum that can drift from it. |
| **Per-slot** | `HttpService::caller_binding().conn_size` | **12,616 B** | |
| **x `MAX_CONNECTIONS`** | | **98.6 KiB** | |

The figures in §3.1 and §3.4 assume a 32-bit target (4-byte length word and
alignment) with the 64 B / 256 B header caps; a 64-bit host's sizes differ.
The bench library (AR-14) `static_assert`s them, compiled only when the target
has 4-byte pointers and those header caps, so a 32-bit adapter build that links
it fails until the tables move with a layout change. This repository's host
build does not compile the assertions. Its Cortex-M33 build (AR-15) compiles
them for the default profile, so it verifies the default profile's figures and
the TX ring, and not those of §3.4.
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

Handlers are given an `HttpResponse` from a service-level pool of
`MAX_PENDING_RESPONSES` objects, claimed at the start of a dispatch or a
deferred completion and released when that turn's response head has been
serialised — never held across a deferral (AR-9), because a deferring handler
does not keep the object. The pool is therefore sized by how many dispatch turns
can be live at once, not by how many requests are deferred. It is not one per
slot: an `HttpResponse` carries a full `HttpHeaders`, the dominant per-slot cost
(§3.5), so one per connection would add `MAX_CONNECTIONS x sizeof(HttpResponse)`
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
different values is detected when `HttpService` is constructed, which aborts
(AR-18).

### 3.5 Header-storage knob

Parsed header storage is the dominant per-slot cost. The caps are **64 B names /
256 B values** (BR-2), shared by both profiles; values beyond the cap are
rejected with `431`, never silently truncated (BR-7). Both are set with the
CMake cache variables `EMB_HTTP_MAX_HEADER_NAME` and
`EMB_HTTP_MAX_HEADER_VALUE`, which put the value on `emb_http::config` as a
usage requirement — they size storage the library and its consumers must agree
on, so a `-D` on a consumer's own target is a layout mismatch rather than an
override, and the `HttpService` constructor aborts on the `ProfileBinding`
mismatch (AR-18).

`Limits::MAX_HEADER_LINE` is derived from the two, so the enforced cap and the
advertised cap are the same number: raising the value cap raises what the parser
accepts rather than leaving storage no request can reach. `HttpService`
static_asserts the relation, so a downstream profile cannot set a line cap that
strands its own storage.

Each cap is the **usable length**, so a name or value of exactly that many
characters is stored whole and a caller may size a buffer against
`HttpHeaders::MAX_HEADER_VALUE` and have the result fit. The underlying fixed
strings are declared one byte larger for their terminator. A rejected store
leaves the existing entry untouched and the header count unchanged — the
rejection and the storage never disagree.

## 4. Architecture requirements (AR)

| ID | Requirement |
|---|---|
| **AR-1** | **No post-init heap except copied bodies.** No heap allocation after `HttpService::start()` returns. Init-time allocation (route table, `std::function` wiring) is permitted and is budgeted separately from static RAM: it happens once, before `start()`, and is bounded by the route table the application declares. *Bounded exception:* copied-mode `set_body` allocates one exact-sized body vector per response; the connection slot takes it over when the response begins and frees it once the response is sent. A copied body over `MAX_BUFFERED_BODY` is never copied: `set_body` returns `BodyResult::REFUSED` before allocating and the service answers `500` (BR-14), and a body a handler reserves or writes directly is answered with the fixed `500` over the cap, or trimmed to its size when its capacity exceeds the cap, before the slot takes it. Live copied-body allocation is therefore at most one body per connection while a response is in flight — hard-bounded by `MAX_CONNECTIONS × MAX_BUFFERED_BODY` — and zero once the connections are idle; a handler that reserves or writes `body` directly allocates what it asks for while it runs. Static and generator bodies allocate zero. That copied bodies leave nothing behind once sent is asserted by host tests. Verified by a net-heap watermark — `emb_util::HeapWatermark` — and not by a per-allocation hook, so the measurable quantity is net growth, and an allocation freed before the sample is one it cannot see. A build whose allocator cannot report net growth, such as one under a sanitiser, says so (`post_init_heap_growth_measured` false in `GET /stats`, AR-14), and the heap checks of t7, t15, t18 and t21 then record `not measured` and never pass on it. |
| **AR-2** | **Copy budget, bounded per direction.** RX: every received byte is copied once from the transport's delivery into the slot's RX assembly buffer, which the parser reads; the request line and header bytes are copied through the parser's token scratch into the stored fields (§3.1), so a request view outlives the buffer's compaction (AR-9); a request body is copied once more into the parser's body buffer (BR-5); bytes not yet consumed are moved to the front of the assembly buffer as it drains; TX: the one copy is body→ring, for every body source: a static body is copied from its storage, a generator's output from its scratch. A transport sends from the ring without a further copy. Buffered mode adds, before that, `set_body`'s copy of the handler's bytes into its body buffer, which is the mode's purpose, and one exact-sized copy when a handler reserved that buffer past `MAX_BUFFERED_BODY` (AR-1); static and generator bodies make neither of those. Established by review of the RX and TX paths: no runtime copy counter exists. |
| **AR-3** | **Lock discipline.** A transport that serialises its callbacks with a lock invokes user callbacks outside it, and every adapter reports the durations of its lock holds through `IPlatform::lock_hold_stats()`. The bench fixes the budget for every adapter: at least 99 % of the sampled holds last at most 500 µs, measured during t5 at the connection cap. An adapter that samples only in some builds, such as a debug build, reports zero samples in the others; t5 then records the lock hold as `not measured` (`lock_hold_measured` false) and never as a pass, and its other checks decide. The deferred-completion record (AR-9) is additionally guarded by a lock held only for the stores that publish or claim it, bounded and containing no transport call. |
| **AR-4** | **Handle safety.** Public connection handles are `{slot index, generation}` integer IDs — never a network stack's own connection pointer. Operations on stale handles are inert while the slot generation differs. A slot's 16-bit generation repeats after 65,535 releases of that slot. |
| **AR-5** | **Backpressure, never truncation.** Response size is unbounded by memory: a resumable response writer fills the TX ring as the transport reports space through `on_writable`. A send is never silently dropped for want of room: `send()` returns the bytes it accepted, the writer keeps the remainder and resumes it on the next writable event, and each generator fill is clamped to `send_credit()`. How a transport sizes its writes to its network stack's queues is the adapter's requirement. |
| **AR-6** | **RX flow control.** Receive credit returns to the transport only for bytes the service has consumed: `consume()` is called for bytes the parser and handler have taken, never for bytes merely delivered. Unconsumed bytes close the receive window against the peer instead of being dropped, so a delivered byte is never silently lost. The exception is a connection that is closing, which consumes and discards what it receives. `Profile::RX_CAPACITY` covers `ADVERTISED_RX_WINDOW`, a `static_assert` in `HttpService`, so a window's worth of delivered bytes always fits the RX assembly buffer. A delivery that would overflow it anyway is discarded and counted in `rx_overflow_drops` (OR-1), which is a fault counter. A transport delivers at most `ADVERTISED_RX_WINDOW` unconsumed bytes per connection; how it turns credit into its network stack's window is the adapter's requirement. |
| **AR-7** | **Wrap-safe millisecond time base.** All deadlines use the transport's 32-bit millisecond clock with signed-difference comparison, correct across the 49.7-day wrap. |
| **AR-9** | **Deferred completion.** A handler may return `Disposition::PENDING` and resolve the request later via `respond(RequestId, ResponseFiller, void*)`. For the whole deferred window the request views (method, URI, headers, body) stay valid and the connection consumes no further pipelined request — buffered bytes hold the receive window closed against the peer exactly as they do behind a backpressured response (AR-6), so a deferring handler applies backpressure rather than accumulating work. The handler does **not** hold the response object across the window: it supplies a filler that the service invokes at completion time, and only if the request is still live, so a late completion cannot write into a recycled entry. `RequestId` is request-scoped — {generation-tagged connection id, request sequence} — so a completion arriving after the connection timed out, was reset, or was reclaimed by a server stop is inert (AR-4), and one arriving after that same connection has begun a later request cannot resolve that later request instead; a second `respond()` for the same request is likewise inert. `respond()` allocates nothing, makes no network-stack call and performs no send: it records the completion under the transport's completion lock, held only for the stores that publish or claim it, and signals the transport, which sends on its next turn. It is therefore safe from any context that lock admits, including another thread or core and, where the transport's lock is interrupt-safe, an interrupt handler. The deferred window is bounded by TR-6, the number of concurrent deferrals by BR-12. |
| **AR-11** | **A caller-owned body declares its lifetime in its type.** `set_body_static` takes a `StaticBody`, which only `StaticBody::outliving_response()` constructs, and whose name is the caller's assertion, written at the call site rather than made silently by a conversion. A `std::span` or `std::string_view` does not convert, so a view into `HttpRequestView` cannot be served as a static body. That storage is the connection's parser buffer, recycled when the handler returns, and the writer re-reads a static body on every backpressure resume — potentially long after that. |
| **AR-13** | **A boundary response is built without an `HttpResponse`.** An `HttpResponse` holds several KiB of headers, and a transport's receive callback can run on a small stack, such as an embedded target's default of 2,048 B. Every parse rejection that answers with a status (BR-1..BR-11) and every `503`, whether from the BR-12 deferral cap or from a response-entry shortage, is therefore written as a fixed head into the connection's response writer, with the reason phrase as a static body, and places no `HttpResponse` in any frame on that path. A peer chooses when a rejection happens, so the frame size cannot depend on traffic. |
| **AR-14** | **One bench library serves every adapter.** `emb_http::bench` registers the benchmark routes on an `HttpService`, so one driver, `tools/bench/bench.py`, measures every adapter's quantities under the same names; the values differ between adapters and the quantities do not. The routes are `GET /ping`, `/payload/<n>`, `/heavy/<ms>`, `/heavy-deferred/<ms>`, `/stream/<n>`, `/bench/static/<n>`, `/bench/buffered/<n>`, `/stats`, `/transport_stats`, `/info` and `/limits`, and `POST /upload` and `/stats/reset`. Everything platform-specific reaches the library through the abstract `emb_http::bench::IPlatform` that the adapter implements. Required of every adapter, so the bench judges the same things on each: uptime, a CPU burn, the counter reset, the build identity, post-init heap growth (AR-1), receive timing (PR-2), lock-hold timing (AR-3), the transport's failed-allocation count (RR-4) and the two functions that lock and unlock the state the deferred-work table shares with the transport (AR-9). A required figure that a build cannot measure is not absent and is never reported as zero. Post-init heap growth, in a build whose allocator cannot report it, such as one under a sanitiser, is reported as `post_init_heap_growth_measured` false with `post_init_heap_growth_bytes` left out, through `IPlatform::heap_growth_measurable()`. Lock hold, in a build that does not sample, is reported as zero samples. The driver records each as `not measured`, which is never a pass; the case's other checks decide, and a case with no other check records `not measured`. Only the figures `std::optional` carries may be absent: the optional members of `IPlatform`, an empty `info_pairs()` span and the optional members of `TransportStats`. Optional, because the transport may have no equivalent: free heap, the pools `rx_buffer_pool`, `tx_segment_pool`, `connection_pool` and `heap`, the `tcp` protocol counters, the transport's connection capacity and retransmission timeout, and adapter-specific `/info` entries (at most `IPlatform::MAX_INFO_PAIRS`, each key and text value within the bounds `platform.hpp` states, so `/info` fits its buffer). An optional figure the adapter does not supply is omitted from its response and never written as zero, and the driver reports each check that needs it as not applicable (§11); a required figure that is absent, or a read that fails or answers any status but 200, fails its check, and it is never not applicable. `/heavy-deferred/<ms>` completes only when the adapter's main loop calls `Bench::poll()`. No platform, SDK, network-stack or operating-system header is included under `src/bench/`. Where the target has 4-byte pointers and the default header caps, the library `static_assert`s the slot-layout figures of §3.1 and §3.4. |
| **AR-15** | **The core builds for a Cortex-M33.** The library builds and links for a Cortex-M33 without an SDK, exceptions or RTTI. The image that instantiates the service, a route, a response and a transport built on `TransportBase` takes at most 8 KiB of static RAM and 104 KiB of flash. |
| **AR-17** | **Error contract.** A failure the caller can act on is reported by return value: `feed()` returns a `ParseResult`, whose error values are the status the service must send; `set_body` returns a `BodyResult`; a failure whose causes all call for the same recovery, such as a failed bind, a route over its cap or a header that does not fit its caps or the table, returns `bool`, as do the Content-Type, static and generator setters of a response for a Content-Type that was not set; `send` and `TxRing::write` return the bytes they accepted; `respond` returns false for a null filler and for a request it can no longer resolve. Each of these results is `[[nodiscard]]`. A peer's rejected connection, malformed request or timeout often has no caller to return to, and `statistics()` counts it (OR-1). The core aborts on a state no caller can recover from: a null transport or a profile mismatch (AR-18) when `HttpService` is constructed, and more teardowns queued within one transport callback than twice the number of connection slots. It throws no exception of its own. |
| **AR-18** | **Profile agreement.** A caller and the library it links agree on the sizing profile: `HttpService` compares the layout the caller's translation unit was compiled against with the library's own, and construction aborts on a mismatch (AR-17). |
| **AR-19** | **Form of a profile.** Each knob of a sizing profile and of its limits policy is a `std::size_t` constant, and `HttpService` does not compile with a profile that lacks one or gives one another type. |

## 5. Performance requirements (PR)

**Verification.** Network-measured performance is recorded and assessed at
review for trends and jumps against the recorded history, under matched profile
and build type with conditions (EN-06.7). A network can move a single run's
figures, so a network-measured figure is a documented expectation, not a
pass/fail limit; the adapter's specification states each expectation's value.
Acceptance evidence is a complete measurement record with conditions and a
review assessment of its trend and any unexplained jump. Device-internal
processing and lock timing retain their mechanised bounds, which the bench
fixes for every adapter (PR-2, AR-3). Functional robustness and protocol timeouts retain
their mechanised checks, including client-observed recovery and closure checks;
those are not speed expectations.

Latency percentiles are P50, P95 and P99 (P99.9 for soak-length runs).
Averages are not acceptance criteria. **TTFB** and **TTLB** are the
client-observed time to the first response byte and to the complete response.
The transport's internal callback timing is recorded separately.

Each row names what is measured and the `bench.py` case that measures it. The
adapter's specification states the numeric throughput and latency targets
(PR-1, PR-3 to PR-7); this specification states none. The internal budget of
PR-2 is fixed by the bench, at 1 ms and a 99 % share, for every adapter.

| ID | Metric | Case |
|---|---|---|
| PR-1 | Keep-alive `GET /ping` TTLB percentiles | t1 |
| PR-2 | TTFB percentiles, and the internal share of it (parse, route, handler and serialise, timed per receive callback up to its first send) that finishes within the internal budget of 1 ms at a 99 % share, which the bench fixes for every adapter. Every adapter reports `receive_*` in `/stats`. | t1 |
| PR-3 | Aggregate requests per second over `MAX_CONNECTIONS` keep-alive connections | t5 |
| PR-4 | Connection churn (connect, `GET`, close): serial p50, and accepts per second driven by `MAX_CONNECTIONS` workers | t2 |
| PR-5 | Single-connection download throughput: the nearest-rank p10 of repeated transfers at each response size from the case's minimum size | t3 |
| PR-6 | Aggregate download throughput over `MAX_CONNECTIONS` connections, excluding loss recovery | t20 |
| PR-7 | Upload throughput of a buffered body, at the `413` boundary | t4 |
| PR-8 | No response-size ceiling: a download larger than the transmit ring is bit-exact | t11 |
| PR-9 | The longest inter-byte gap on any connection when `MAX_CONNECTIONS` connections arrive together is expected to be at most twice the transport's retransmission timeout plus one segment's delivery under a saturated connection cap. Not applicable where the adapter reports no `retransmission_timeout_ms` in `/info`. | t20 |

## 6. Reliability and availability requirements (RR)

Each row names the `bench.py` case that checks it. The case supplies the counts
and deadlines, and the adapter's specification states any target value that a
row leaves open.

| ID | Requirement | Case |
|---|---|---|
| RR-1 | Consecutive peer RSTs and aborts mid-request leak no slot: every slot accepts immediately afterwards, `/stats` shows at most the requesting connection as active, and `disconnect_peer_reset` counts the resets within the case's tolerance for a reset classified as a plain close. | t8 |
| RR-2 | **Recovery:** after a mixed run of RSTs, malformed frames and slow-header connections, a fresh client receives a `/ping` response within the case's recovery deadline. | t21 |
| RR-3 | **Slot exhaustion:** the connection beyond `MAX_CONNECTIONS` is refused by the transport and counted in `refusals_slot_full`; the existing connections are unaffected. | t5 |
| RR-4 | **Abuse soak:** no heap growth beyond the bounded copied-body growth AR-1 permits, no slot leaks, a self-consistent counter set, and no failed transport allocations (`alloc_failures` and the `err` field of each pool that `/transport_stats` reports). A run's record states its duration. A pool the adapter does not supply is skipped; the required figures are always judged, except heap growth where the build cannot measure it, which is `not measured` and never a pass (AR-14). | t7, t21 |
| RR-5 | Keep-alive reuse rate, when the client requests reuse within the configured limits. | t6 |
| RR-6 | **Receive-buffer pool pressure degrades to throttling:** every slot's receive window full at once, the most the adapter's pool sizing lets arrive, causes window throttling and never stream corruption, a dropped byte, a crash or a failed transport allocation. Where the adapter reports no `rx_buffer_pool` in `/transport_stats`, only the pool part is not applicable. | t22 |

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
| BR-7 | Header storage overflow (`HttpHeaders::set` failure) | — | `431` — **never a silent drop or truncation** | — |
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
builds no `HttpResponse` (AR-13), so it needs no deferral slot, no heap and no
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
synthesising a response: the handler still holds the response object, so writing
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
| OR-2 | Counters exposed as JSON via `GET /stats` and reset via `POST /stats/reset` (bench library, AR-14). The service's counters, `post_init_heap_growth_measured`, `lock_hold_samples`, `lock_hold_within_500us`, `lock_hold_max_us` and the `receive_*` timing fields are always present; `post_init_heap_growth_bytes` is present only when `post_init_heap_growth_measured` is true, and `free_heap_bytes` only when the adapter supplies it. `GET /transport_stats` always reports `alloc_failures`, the failed allocations in the transport that no reported pool's `err` already counts, so an allocation failure is counted once. It reports the other fields the transport supplies, each present or omitted and never zero-filled: the pools `rx_buffer_pool`, `tx_segment_pool`, `connection_pool` and `heap`, each `{avail, used, max, err}`, and `tcp` with `{xmit, recv, drop, memerr}`. `POST /stats/reset` resets the service's counters and the adapter's resettable ones, and reports the connections open at the reset. |
| OR-3 | Configured limits (all BR/TR values) exposed via `GET /limits` so the benchmark driver auto-configures. |
| OR-4 | Build and profile identity (version, board, profile name, build type) exposed via `GET /info`, with `transport_connection_capacity` and `retransmission_timeout_ms` where the adapter has them, followed by the adapter's own entries. |

## 11. Measurement methodology

- **Percentiles, not averages**: nearest-rank P50/P95/P99 (+P99.9 for soak); at
  least 500 samples for any p99 claim.
- **Warm-up**: discard an initial warm-up batch before sampling.
- **Units**: a KB is 1,024 B in every throughput figure here, as `bench.py`
  computes them.
- **Network environment**: record conditions and the default fifteen-request
  keep-alive HTTP bursts before and after the selected tests. Their min/median/
  max latency, sample count and errors are review evidence, never a verdict.
  A reviewer compares the same profile and build type with earlier runs and
  their observations. A persistent shift or a sudden step outside the history's
  usual spread warrants investigation; one noisy run is not an automatic
  failure. Keep the observation and its conditions. Idle ICMP is not a
  substitute for the HTTP burst.
- **Result format**: `bench.py` writes a JSON artefact
  (`results/bench-<timestamp>.json`) with `format_version` 2, measured figures,
  both network-health summaries, functional and device-internal verdicts, and
  the conditions of the run: build type, profile, board and the adapter's own
  `/info` entries. A check on a field that an adapter may leave absent (free heap, a pool, the
  `tcp` counters, the retransmission timeout) carries the value `not
  applicable` when the adapter omits it, in the artefact and in the printed
  table. It neither passes nor fails, and the exit status ignores it. A
  required figure (AR-14) that is absent, or that could not be read, fails the
  check; a read that answers any status but 200 could not be read. A required
  figure that the build cannot measure, post-init heap growth under a sanitiser
  or lock hold in a build that does not sample, carries the value `not
  measured`: never a pass and never a failure, so the case's other checks decide
  the exit status, and a case with no other check records `not measured`. A case that raises is recorded with its traceback and the run
  continues.
- **Baselines**: each adapter keeps its own baseline records, in the same
  format version, and passes their directory with `--baseline-dir`. A baseline
  is named `<board>-v<major>.<minor>-<profile>[-<variant>].json`: the board and
  profile that `/info` reports, unchanged, the library release measured, and
  the variant `debug` for a Debug build and none otherwise. The driver compares
  a run with the file of the newest release whose whole name matches it, major
  and minor compared as numbers. With no match, or a directory that cannot be
  read, the comparison is `unavailable`, and the reason gives the expected name
  and the directory. Without the option there is no comparison. A
  comparison records numeric differences and no performance verdict, and no
  numerical comparison changes the exit status.
  A baseline without `format_version` is version 1; versions 1 and 2 name the
  compared figures alike and compare alike. Committed records stay unchanged.
  Review assesses trends and jumps.
- **A/B protocol**: comparative runs execute on identical hardware, in the
  same session, interleaved.

## 12. Traceability matrix

Evidence is host tests, named by their CTest target: `emb_http_http_tests`,
`emb_http_tcp_tests`, `emb_http_util_tests`, `emb_http_testing_tests`,
`emb_http_bench_tests`, the `emb_http_parser_fuzz` and `emb_http_service_fuzz`
libFuzzer targets, the CTest case
`emb_http.StackUsage.BoundaryResponsesBuildNoHttpResponse` and the
`emb_http_refuses_discarded_*` compile-failure tests. AR-15's evidence is the
cross build of `tests/firmware/` and the `footprint` gate.
`emb_http_core_tests` runs in the same suite and is cited by no row, as are the
compile-failure tests `emb_http_refuses_former_*_name` and
`emb_http_former_*_name_is_the_new_type` of the deprecated type aliases.
Test IDs `t1` to `t22` are the cases of `tools/bench/bench.py`. This repository
runs none of them: each needs an adapter serving the bench routes on a target.
A transport adapter's own tests, and every measurement on a target, are the
adapter's evidence.

Requirement IDs are cited in the code and tests that implement and exercise
them; review checks these citations (EN-02.1).

| Req | Test(s) | Pass criterion |
|---|---|---|
| AR-1 | `emb_http_http_tests` — `SetBodyOverTheCapAllocatesNothing`, `ARefusedCopiedBodyIsFreedNotHeld`, `SpareBodyCapacityIsNotCarriedIntoTheSlot`, `ASentCopiedBodyIsNotHeldByTheSlot`, `ACopiedBodyStalledMidSendIsFreedWhenThePeerResets`, `StaticBodyAndGeneratorRoutesAllocateNothingAfterStart` | A rejected copied body allocates nothing, no slot holds more than `MAX_BUFFERED_BODY` in flight, and a sent or torn-down response leaves its slot holding nothing. Static and generator bodies allocate nothing: `emb_util::testing::AllocationGuard` counts zero allocations over steady-state turns of a static-body route and a generator route through the fake wire after `start()`. The test measures only after warm-up turns that let the fake wire's logs grow, so it detects an allocation on every turn but not a one-time or amortised one. On a live adapter t7, t15, t18 and t21 read the net heap growth through `/stats` and record it as `not measured`, never as a pass, where the build cannot report it; `emb_http_bench_tests`: `StatsLeavesOutHeapGrowthAndSaysItIsNotMeasured`. |
| AR-2 | Review of the RX and TX paths | RX copies each byte from the transport's delivery into the assembly buffer, the head through the parser's scratch into its stored fields, and a body once more into the parser's body buffer; TX copies each body source once into the ring, buffered mode adding `set_body`'s copy (and the over-reserved trim). Review-only: no runtime counter exists |
| AR-3 | t5; `emb_http_bench_tests`: `PollTakesTheSharedStateLockInBalancedBrackets`, `PollBurnsOutsideTheSharedStateLock`, `StatsReportsEveryPlatformFieldTheAdapterSupplies` | **Device-internal; mechanised.** During t5 at the connection cap, at least 99 % of the sampled lock holds last at most 500 µs. Zero samples, which an adapter that samples only in some builds reports in the others, give `lock_hold_measured` false and `not measured`, never a pass, and the other t5 checks decide; a `/stats` that could not be read at the cap fails t5. On the host, `Bench::poll()` takes the lock in balanced brackets and burns outside it. The adapter's own tests cover its lock discipline. |
| AR-4 | `emb_http_tcp_tests` — `SlotTableTest.StaleHandleAfterReuseDoesNotResolve`, `SlotTableTest.GenerationNeverIssuesZeroAcrossTheWrap`; `emb_http_http_tests` — `RespondAfterPeerResetIsInert` | Stale-handle/ABA tests: a generation mismatch resolves to no slot and the operation is inert. |
| AR-5 | `emb_http_http_tests` — `LargeResponseStreamsWithoutTruncationUnderBackpressure`, `GeneratorBodyStreamsLargeBodyBitExactUnderBackpressure`, `ChunkedResponseStreamsBitExactUnderBackpressure`, `PartiallyAcceptedContinueResumesWithoutCorruption`; `emb_http_util_tests` — `PartialAckThenRefillUsesFreedSpace` | A 256 KiB generator body streams bit-exact through a 512 B send capacity; a short send resumes on the writable event without corruption; the ring refills into space a partial acknowledgement freed. |
| AR-6 | `emb_http_http_tests` — `PipelinedBurstLargerThanTheWindowIsNeverDropped`, `ParkedDeferralWithBufferedBytesCountsAsWindowThrottle`; `emb_http_testing_tests` — `DeliverThrottlesByReceiveWindow` | A pipelined burst larger than the receive window is answered in full with `rx_overflow_drops` = 0 and `rx_window_throttle_events` > 0; bytes held behind a parked deferral count as throttling; the fake delivers no more than the window and reopens it only for the bytes `consume()` returns. `RX_CAPACITY >= ADVERTISED_RX_WINDOW` is a compile-time assertion in `HttpService`, `emb_http_config_tests` (`profile_binding_test.cpp`) and `consumer_smoke.cxx`. |
| AR-7 | `emb_http_tcp_tests`, including `TimeReachedTest.CorrectAcrossThe32BitWrap` and `MsUntilNext*` | Deadline tests across the 2³² ms wrap boundary. `ms_until_next()` (an installed detail header, not public API) agrees with expiry across the wrap. |
| AR-9 | `emb_http_http_tests` — the `DeferredTest` and `PendingPoolTest` cases, `StopTakesTheCompletionLockAfterClosingTheServer` | View lifetime across the deferred window; pipelining held; stale and duplicate `respond()` inert. `respond()` performs no send itself and signals the transport. The completion lock is taken after `close_server()` and when `listen()` failed. |
| AR-11 | Compiler; `emb_http_http_tests` — `ARequestViewCannotBecomeAStaticBody` | `set_body_static(request.body, ...)` does not compile: `cannot convert 'std::span<const unsigned char>' to 'emb_http::StaticBody'`. The test asserts the property the diagnostic rests on — that neither a span nor a string view converts — so a conversion added later fails there rather than silently restoring the trap. |
| AR-13 | CTest `emb_http.StackUsage.BoundaryResponsesBuildNoHttpResponse`; `emb_http_http_tests` — `ABoundaryResponseHasAFixedHeadAndTheReasonAsBody` | GCC's `-fstack-usage` report for `http_service.cpp`, compiled for the host without sanitiser instrumentation, lists no function with a frame over 1,024 B, so neither `serialize_error` nor `serialize_service_unavailable` holds an `HttpResponse`; every rejection still answers its status, `Connection: close` and reason-phrase body |
| AR-14 | `emb_http_bench_tests`: `BenchTest` and `JsonWriterTest` cases, listed per route below; the `consumer` gate cases `default` and `p8-rp2350`, which build `Bench` against the installed package | Every route answers its documented response over the fake transport with a fake platform: `/ping`, `/payload`, `/stream`, `/bench/static` and `/bench/buffered` serve the alphabet pattern at the requested size and reject a size out of range (`/bench/buffered` answers `413` above the profile's cap); `/upload` reports the byte count and sum; `/heavy` burns the requested time through the platform and `/heavy-deferred` completes only through `Bench::poll()`, burning outside the platform's lock; with the work table full it answers inline. `/transport_stats` always writes `alloc_failures` and writes exactly the optional fields the platform supplies; `/stats` always writes the heap-growth, lock-hold and receive figures and writes free heap only when supplied; `/info` writes each optional field only when supplied, ends with the platform's pairs and fits its buffer with the most pairs the platform's bound allows; `/stats/reset` resets the service and calls the platform's reset once. The JSON writer escapes quotes, backslashes and control characters, passes bytes at and above 0x80 through unchanged, and fails instead of truncating. The 32-bit layout assertions compile only for 4-byte pointers and the default header caps, so here only the Cortex-M33 build (AR-15) compiles them, for the default profile. Review: no file under `src/bench/` includes a platform, SDK, network-stack or operating-system header. |
| AR-15 | `tests/firmware/http_probe.cpp` and `tests/firmware/extras_probe.cpp`, built in the `cross-m33` tree; the `footprint` gate with its `[[footprint]]` row in `house.toml` | The library sources and both probes compile under `arm-none-eabi-gcc` for Cortex-M33 with `-fno-exceptions` and `-fno-rtti`, and both probes link with no SDK library: the first through `emb_http::core`, the second through `emb_http::bench` and `emb_http::testing`. The gate reads the first probe's static RAM and flash against the budgets. |
| AR-17 | `emb_http_http_tests`: `RejectsMalformedRequestLines`, `SetBodyReportsWhatItDid`, `SetBodyOverTheCapAllocatesNothing`, `RejectsOverlongNameOrValueWithoutStoringAnything`, `StoresAMethodOfExactlyMethodCapacityCharacters`, `RejectsAnOverlongPattern`, `RejectsAHeaderBeyondTheTableCap`, `StopTakesTheCompletionLockWhenListenNeverSucceeded`, `RespondOnAnUnknownRequestIsInert`, `ParseErrorClassCountersAreTracked`, `RefusalsCounterIncrementsWhenSlotsFull`, `HeaderTimeoutClosesSlowlorisAndCountsIt`, `NullTransportAborts`, `MismatchedProfileBindingAborts`; `emb_http_testing_tests`: `SendIsCreditBasedAndCapturesBytes`, `TeardownQueueOverflowAborts`; `emb_http_util_tests`: `WriteReportsCreditAndCapsAtCapacity`; CTest `emb_http_refuses_discarded_listen`, `emb_http_refuses_discarded_header_set`, `emb_http_refuses_discarded_set_body`; the `cross-m33` build (AR-15); review | Each failure reaches the caller by the stated return value and each peer event its counter; a null transport, a mismatched binding and an overflowing teardown queue abort. A discarded result of `HttpHeaders::set` or `HttpResponse::set_body` does not compile under `-Werror`, nor does one of `ITcpTransport::listen` under Clang; GCC does not report a discard through a virtual call that it cannot resolve statically, and `emb_http_refuses_discarded_listen` is registered for other compilers only. The core compiles without exceptions, so it throws nothing itself; review checks the return types, and the attribute on the other functions. |
| AR-18 | `emb_http_http_tests`: `MatchingProfileBindingConstructs`, `MismatchedProfileBindingAborts`, `ProfileBindingDetectsSlotLayoutDrift` | The library's own binding constructs a service; a binding that differs in a capacity or in the slot's size or alignment aborts. |
| AR-19 | `emb_http_config_tests`: `ProfileConceptTest.TheLibraryProfilesSatisfyIt`, `RefusesALimitThatIsNotASize`, `RefusesAProfileKnobThatIsNotASize`, `RefusesAMissingKnob` | The library's limits and profiles satisfy the concepts; each of the eight limits and five profile knobs, given a signed type alone, is refused, as is a profile knob of another unsigned width; a policy and a profile that each lack one knob are refused. `HttpService` asserts that the active profile satisfies `HttpProfile`. |
| PR-1 | t1 | **Network-measured; review.** t1 records latency percentiles and the history comparison. Review the same profile and build type, conditions and network-health bursts for trends and jumps; no numerical miss fails the run. The adapter's specification states the expectation. |
| PR-2 | t1; `emb_http_bench_tests`: `StatsReportsEveryPlatformFieldTheAdapterSupplies`, `StatsOmitsFreeHeapAndReportsTheRequiredFiguresAsZero` | **Mixed.** Device-internal, mechanised: the share of receive callbacks processed within 1 ms, read from `receive_samples` and `receive_within_1ms`, must reach 99 %, for every adapter. A `/stats` that could not be read, or one with no samples, fails. Network-measured, review: TTFB percentiles and their history comparison. |
| PR-3 | t5 | **Network-measured; review.** Record requests per second at `MAX_CONNECTIONS` and the history comparison. Workload errors, RR-3 and the lock-hold timing the adapter supplies remain mechanised. |
| PR-4 | t2 | **Network-measured; review.** Record the serial connection p50 and the accepts per second under `MAX_CONNECTIONS` workers, alongside client rate, stalls and history. Accept counts use the service counter, but the load crosses the network, so the rate is not device-internal. Failed exchanges or missing required stats remain mechanised failures. |
| PR-5 | t3 | **Network-measured; review.** At each swept size from the case's minimum, record repeated transfers and the p10, median and minimum throughput, plus the history comparison. Completion and truncation checks remain mechanised, with no speed gate. |
| PR-6 | t20 | **Network-measured; review.** Record aggregate and stall-free throughput at `MAX_CONNECTIONS`, stalls and the history comparison. Complete transfers and zero failed transport allocations remain mechanised. |
| PR-7 | t4 | **Network-measured; review.** Record buffered upload throughput and the checksum and size observations at the accepted boundary, plus the history comparison. No upload-speed verdict. |
| PR-8 | t11 | A download larger than the transmit ring is bit-exact. |
| PR-9 | t20 | **Network-measured; review.** Record the worst inter-read gap and its comparison with history. The expectation is twice `retransmission_timeout_ms` plus the case's segment-delivery allowance; it is informational, not a limit. t20 reports it as not applicable where `/info` has no `retransmission_timeout_ms`. Complete transfers and allocation checks remain mechanised. |
| RR-1 | t8 | No slot leaked after the case's resets; immediate full-capacity accept. |
| RR-2 | t21 | After the case's mixed events (a peer RST mid-request, a malformed request line, a header line over the cap and a slow head), a fresh client's `/ping`, timed from connect to the full response, completes within the recovery deadline while two slow heads still hold their slots, and the service reclaims those through the header timeout; every abuse request gets its expected status. |
| RR-3 | t5 | The connection beyond `MAX_CONNECTIONS` is refused and `refusals_slot_full` increments; the existing connections are unaffected. The adapter's tests show the refusal at its transport. |
| RR-4 | t7, t21; `emb_http_http_tests` — `TheCountersAccountForEveryConnection`; `emb_http_bench_tests`: `TransportStatsReportsEveryFieldTheAdapterSupplies`, `TransportStatsWithNoOptionalFieldSuppliedHoldsOnlyTheCount` | t7 under mixed load and t21 under abuse, each recording its duration: no request errors (t7), no failed transport allocation (t7; the delta of `alloc_failures` and of the `err` field of `heap`, `rx_buffer_pool` and `tx_segment_pool` in `/transport_stats`; `connection_pool.err` is recorded and not judged, because a refused connection is RR-3), heap inside AR-1's bound (both; `not measured` where the build cannot measure growth) and flat (t7), every slot free once the load stops, and `accepts` plus the connections open at the reset equal every disconnect reason plus `active_connections`, the timeout total its kinds and `parse_errors` its classes. A pool the adapter does not supply is skipped, and `tcp.memerr` is recorded beside the verdict and not judged. An unreadable `/transport_stats` or `/stats` fails the case. |
| RR-5 | t6 | The reuse rate reaches the case's minimum, adjudicated by the run: every request after the first on a connection and within the keep-alive limit counts as one relying on reuse, so a server closing early lowers the rate rather than shortening the denominator. |
| RR-6 | t22 | Every slot at once holds a backpressured download with pipelined requests behind it, more than any profile's receive window; then every response is bit-exact and complete, `rx_window_throttle_events` is at least `MAX_CONNECTIONS`, `rx_overflow_drops` is 0, the transport reported no failed allocation, and the service still answers. The `rx_buffer_pool` high-water mark and `tcp.memerr` are recorded beside the verdict. Where `/transport_stats` has no `rx_buffer_pool`, t22 reports only the pool part as not applicable, and the other conditions still decide the case. |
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
| OR-2 | `emb_http_bench_tests`: `StatsReportsTheServiceCountersAndUptime`, `StatsOmitsFreeHeapAndReportsTheRequiredFiguresAsZero`, `StatsLeavesOutHeapGrowthAndSaysItIsNotMeasured`, `StatsReportsEveryPlatformFieldTheAdapterSupplies`, `StatsFitsItsBufferWithEveryFieldPresent`, `StatsResetZeroesTheServiceAndCallsThePlatform`, `TransportStatsReportsEveryFieldTheAdapterSupplies`, `TransportStatsWithNoOptionalFieldSuppliedHoldsOnlyTheCount`, `TransportStatsReportsTheAllocationFailureCount`, `TransportStatsReportsEachPoolAloneUnderItsOwnName`, `TransportStatsReportsTheTcpCounters` | `/stats` reports the service counters and the required platform figures, free heap only when supplied and heap growth only when the build measures it, with `post_init_heap_growth_measured` false otherwise; `/transport_stats` reports `alloc_failures` and exactly the optional fields supplied, with no zero for an absent one; `/stats/reset` zeroes the service's counters, calls the platform's reset once and reports the connections open at the reset. The worst-case `/stats` document fits its buffer. |
| OR-3 | `emb_http_bench_tests` — `LimitsReportsTheCompiledLimitsAndTimeouts` | `/limits` reports the compiled limits and the configured timeouts the boundary and timeout cases read. The client falls back when `/limits` is unavailable, so an adapter's device inspection covers the complete field set. |
| OR-4 | `emb_http_bench_tests`: `InfoReportsTheIdentityAndTheServiceConfiguration`, `InfoReportsTheTransportFiguresOnlyWhenSupplied`, `InfoOmitsTheTransportFiguresTheAdapterDoesNotSupply`, `InfoEndsWithTheAdapterSpecificPairs` | `/info` reports the platform's identity and the service configuration, the transport figures only when supplied, and the adapter's pairs last, escaped. |
