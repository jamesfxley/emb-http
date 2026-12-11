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
