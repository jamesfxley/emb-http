# Future work

Work deliberately not done, one entry per deferral, in the form `EN-03.7`
defines.

## FW-2 — Handler execution off the transport's context

### What is absent

Parsing, routing and handlers run on the context that drives the transport, so
handler CPU time adds directly to network-path latency. The deferred-completion
API that admits moving the work is built and specified: a handler returns
`Disposition::PENDING` and resolves the request later through `respond()`
(AR-9, BR-12, TR-6). The executor that would run that work on another thread or
core, `IHandlerExecutor`, does not exist.

### Why it is not built

The API defines lifetime and ownership. An executor needs cross-context memory
ordering, and one allocation decision remains. The pooled response body vector
would be written from the executor's context, which needs a thread-safe
allocator, or bodies reserved at init, which retires AR-1's bounded copied-body
exception.

### What would have to be true to build it

The pooled-bodies or allocator decision is taken. Then the transport, the
parser and the response writer stay on the transport's context; handlers run on
the executor through static bounded queues; queue overflow answers 503 through
BR-12; and with no executor registered the service keeps the existing
behaviour. Acceptance: measured on each adapter's target, handler load on the
executor leaves the latency of a trivial route within its reference record, and
post-init heap growth is zero.

### Version cost

Not breaking under `EN-06.1` for the executor seam, which is additive and
inert until an executor is registered. Breaking if pooled bodies are reserved
at init, because that retires a specified guarantee (AR-1).

### Affected repositories

emb-http and every transport adapter.

## FW-3 — Server-side TLS

### What is absent

The server speaks cleartext HTTP only. There is no TLS listener and no
certificate handling.

### Why it is not built

TLS depends on handler execution off the transport's context because
handshakes are CPU-heavy (FW-2). Building TLS first would put the most
expensive operation the server performs directly in the network path.

### What would have to be true to build it

FW-2 is built. Then TLS is provided by an adapter's network stack behind the
`ITcpTransport` seam, server-only; mutual TLS stays out of scope. Acceptance,
made normative in the specification revision that lands it: handshake latency
measured on each adapter's target with concurrent TLS connections, and
plain-HTTP behaviour identical to before.

### Version cost

Breaking under `EN-06.1`. The no-copy transmit contract does not survive TLS,
because encryption writes into its own buffer, so `send_credit` semantics
change and the zero-copy claim in the specification stops being true as
written. The resource budgets are replaced rather than extended.

### Affected repositories

emb-http and every transport adapter.

## FW-4 — Automated tests of the bench driver

### What is absent

`tools/bench/bench.py` has no automated tests.

### Why it is not built

This repository has no Python test gate, and a runner added for one file would
be machinery the repository's gates do not run. The driver's verdicts are
exercised only when an adapter runs it against a target.

### What would have to be true to build it

The repository gains a Python test gate. The first targets are the pure
helpers: `verdict`, `supplied`, the allocation helpers
(`transport_alloc_failures`, `transport_alloc_verdict`, `recorded_memerr`),
`baseline_filename` and `history_comparison`. Acceptance: each helper has a
test that fails under a mutation of the code it covers, including a failed
read, which must fail a check rather than make it not applicable.

### Version cost

Not breaking under `EN-06.1`: the driver is a tool, not an installed
interface.

### Affected repositories

emb-http.

## FW-5 — Figures an adapter may leave absent or unmeasured

### What is absent

The bench's platform interface leaves some figures optional, and the driver
reports the checks that need them as not applicable when an adapter omits
them. Some required figures a build cannot measure, and the driver reports
those checks as not measured, never as a pass. Every adapter supplies the rest:
post-init heap growth where its build can measure it, receive timing, lock-hold
timing where its build samples it, and failed allocations.

May be absent (not applicable):

- `rx_buffer_pool` (RR-6, t22), `tx_segment_pool`, `connection_pool` and
  `heap` (the pool `err` fields in RR-4): not every transport has such a
  pool, and a transport that does not manage these pools itself has nothing to
  report. Closing it: a transport-neutral definition of each pool that every
  adapter can fill, or a decision to drop the pool fields.
- `retransmission_timeout_ms` (PR-9, t20): the figure is a transport's initial
  retransmission timeout, which lwIP configures at build time. The research
  behind this deferral did not establish a documented equivalent for a socket
  transport; that is unconfirmed. Closing it: an official source for the
  equivalent timeout on each adapter's transport.
- The whole `tcp` group, `xmit`, `recv`, `drop` and `memerr` (t12; `tcp.memerr`
  is also recorded by t7, t20 and t22): lwIP counts segments, drops and memory
  errors for the whole stack. No documented per-connection or per-process
  Linux counter has that meaning; the kernel's SNMP counters are system-wide
  and move with other processes' traffic. Closing it: a per-process or
  per-listener counter with documented meaning on each adapter's transport.
- Free heap (the plateau check of t7): Linux has no equivalent of the Pico's
  free-heap figure, the room left below the stack. glibc's free-block total
  covers only the main arena, which is a different quantity. Closing it: a
  single definition of free heap that every allocator can report.
- `transport_connection_capacity` (`/info`): lwIP bounds connections with a
  fixed pool of protocol control blocks. A socket transport may have no such
  fixed table, and what bounds its connections is unconfirmed. Closing it: a definition of the capacity that means the same
  on each transport.

May be not measured (the check records not measured, never a pass):

- Post-init heap growth under a sanitizer (AR-1; t7, t15, t18, t21): a
  sanitizer replaces the allocator whose figure the adapter reads, so the
  adapter has no growth figure to report. Closing it: a
  growth measure that a sanitized build can report, or a run of the case in a
  build without the sanitizer.
- Lock hold in a build that does not sample it (AR-3; t5): pico-http compiles
  its sampler out of a release build, and such a build reports zero samples.
  Closing it: a sampler that every build keeps, or a rule that the case runs
  only in a build that samples.

### Why it is not built

Each figure has no documented equivalent that every adapter can measure the
same way. Requiring one now would make the bench demand a figure of one
transport that another cannot supply, or accept a figure that means something
else. The sources are the Linux `tcp_info` structure and kernel SNMP counter
documentation, lwIP's statistics source and glibc's `mallinfo2`.

### What would have to be true to build it

For each figure, an equivalent that the specification defines in
transport-neutral terms and that every adapter measures the same way, so the
check judges the same thing everywhere. Every exception above is reconsidered
as a whole, not one at a time. Acceptance: the figure moves from optional to
required in `Platform`, or its build measures it, and the specification and
the driver stop reporting the check as not applicable or not measured.

### Version cost

Breaking under `EN-06.1` for every adapter, because a pure virtual member is
added to `Platform`.

### Affected repositories

emb-http and every transport adapter.
