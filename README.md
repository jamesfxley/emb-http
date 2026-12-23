# emb-http

[![CI](https://github.com/jamesfxley/emb-http/actions/workflows/ci.yml/badge.svg)](https://github.com/jamesfxley/emb-http/actions/workflows/ci.yml)

emb-http is a portable C++20 HTTP/1.1 server core for embedded targets. It
parses requests, routes them to handlers, frames responses and enforces
timeouts and size limits. It owns no sockets and no network stack: a transport
adapter implements `ITcpTransport` and drives the core. Fixed connection slots,
parser buffers and a transmit ring bound its core storage. Boundary failures
return HTTP errors; the connection cap rejects excess connections at the
transport level. The [allocation model](docs/architecture.md#allocation)
describes the bounded copied-body exception.

The core needs no Pico SDK, no lwIP and no operating-system network API. It
builds with a host compiler, and with `arm-none-eabi-gcc` for a Cortex-M33.

All public symbols live in `namespace emb_http` with headers under the
`emb_http/` prefix.

## Adapters

Transport adapters implement `ITcpTransport` in their own repositories. The
[usage guide](docs/usage-guide.md#porting-a-custom-transport-or-profile)
describes how to write one.

An adapter serves the shared benchmark routes by linking `emb_http::bench` and
implementing its `IPlatform` interface. One driver, `tools/bench/bench.py`,
measures every adapter, and each adapter keeps its own target values and
baseline records. The [usage guide](docs/usage-guide.md#benchmarking-an-adapter)
describes the wiring.

## Quick start

```cmake
include(FetchContent)
FetchContent_Declare(emb_http
    GIT_REPOSITORY https://github.com/jamesfxley/emb-http.git
    GIT_TAG v0.1.1)  # pin the release you build against
FetchContent_MakeAvailable(emb_http)

target_link_libraries(app PRIVATE emb_http::core)
```

An installed package is found with `find_package(emb_http CONFIG REQUIRED)`.

<!-- example: readme_quick_start -->
```cpp
#include "emb_http/emb_http.hpp"

// make_transport() returns the transport adapter's ITcpTransport.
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

Responses use copied, static or generated bodies. A generator with a known
length uses `Content-Length`; one without a length uses chunked framing for
HTTP/1.1 or close-delimited framing for HTTP/1.0. `HEAD` uses a registered
`GET` handler unless a `HEAD` handler is registered. The [usage
guide](docs/usage-guide.md) covers each mode.

Host code injects the fake transport to run without a network:

<!-- example: readme_host_fake -->
```cpp
emb_http::HttpService server(
    std::make_unique<emb_http::testing::FakeTcpTransport>());
// The fake binds unless a test calls set_listen_result(false).
static_cast<void>(server.start(80));
```

## Layout

| Target | Contents |
|---|---|
| `emb_http::http` | `HttpService` (routing, incremental parsing, streaming responses, keep-alive, timeouts, statistics) and the `HttpRequestView`/`HttpResponse` message types |
| `emb_http::tcp` | The `ITcpTransport` interface, connection IDs, slot table, timeout scheduler and `TransportBase`, the base class for transport adapters |
| `emb_http::config` | The sizing profile, boundary limits and slot count. Carries the profile selection as a usage requirement, so a consumer is compiled against the same layout it links |
| `emb_http::util` | `TxRing`, the header-only transmit ring. `FixedString` and the byte accessors are emb-util's |
| `emb_http::bench` | The benchmark routes (`Bench`) and the `IPlatform` interface an adapter implements to supply uptime, CPU burn, counters and identity. Installed with the package and not part of `emb_http::core` |
| `emb_http::testing` | `FakeTcpTransport` and `ServiceHarness`: drive the HTTP layer from host tests (deliver bytes, ack sends, inject RSTs, advance time). Installed with the package |
| `emb_http::core` | Umbrella INTERFACE target linking `config`, `util`, `tcp` and `http` |

The emb-util dependency is pinned in CMakeLists.txt. The `infra` submodule
supplies the pinned House build support. Source overrides are explicit;
sibling checkouts are not discovered.

## Building & tests

Initialise the pinned dependencies with `git submodule update --init
--recursive`. House supplies build helpers, gates and the devcontainer.

```sh
python3 dev.py check
python3 dev.py build --tree host
python3 dev.py build --tree cross-m33
python3 dev.py gate consumer
```

[docs/orientation.md](docs/orientation.md) explains the profile matrix.
The [build and toolchain guide](infra/guides/cxx-build-and-toolchain/SKILL.md)
covers shared commands.

Host tests are configured only when emb-http is the top-level project and
not cross-compiling. A top-level cross build instead builds the probes of
`tests/firmware/`, which nothing runs (AR-15).

## Sizing profiles

Every static allocation is sized from a compile-time profile. Two are shipped:

| Profile | Buffered body | TX ring | Receive window |
|---|---|---|---|
| `default` | 2 KiB | 4×MSS | 2×MSS |
| `p8-rp2350` | 8 KiB | 4×MSS | 4×MSS |

Select one whole-build at configure time with `EMB_HTTP_PROFILE`, whose
values are `default` and `p8-rp2350`; any other value fails the configure:

```sh
cmake -B build -DEMB_HTTP_PROFILE=p8-rp2350 ...
```

The profile selection propagates through `emb_http::config` to consumers and
transport sizes. An adapter binds its network stack's window and buffer
options to these sizes. The [custom-profile
guide](docs/usage-guide.md#a-custom-profile) covers replacement profiles. The
header caps are set independently with `EMB_HTTP_MAX_HEADER_NAME` and
`EMB_HTTP_MAX_HEADER_VALUE` ([specification
§3.5](docs/technical-specification.md#35-header-storage-knob)).

## Documentation

- [Documentation index](docs/README.md): what each document is for
- [Orientation](docs/orientation.md): commands, conventions and traps, before
  a first change
- [Contributing](CONTRIBUTING.md): how a change is proposed, and what the gates
  ask of it
- [Technical specification](docs/technical-specification.md): normative;
  requirement IDs `AR/PR/RR/BR/TR/NR/OR`, their pass criteria and the traceability
  matrix
- [Architecture](docs/architecture.md): how the core works: connection
  slots, RX/TX paths, backpressure, timeouts, observability
- [Usage guide](docs/usage-guide.md): routes, body modes,
  configuration, host testing, writing an adapter
- [Standing deviations](docs/deviations.md): scope-wide rule suppressions and
  their review dates
- [Releases](https://github.com/jamesfxley/emb-http/releases): what changed per
  release, and what to change in your code when an API broke

## Releases

Public API compatibility and release notes follow [EN-06.1 and
EN-06.3](infra/standard/engineering/06-release-and-versioning.md).
[Releases](https://github.com/jamesfxley/emb-http/releases) include migration
steps.

## AI-assisted development

This project is developed with AI assistance. Design decisions, review and
acceptance are human; an AI agent writes and refactors code under direction and
against a written engineering standard. Every change passes the repository's own
gates before it lands.

This section is a disclosure and gives no warranty. The terms in
[LICENSE](LICENSE) apply unchanged, including its disclaimer of warranties.
