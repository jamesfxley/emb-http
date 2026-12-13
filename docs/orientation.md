# emb-http

emb-http is a portable C++20 HTTP/1.1 server core: parser, router, response
writer, timeouts and the transport interface that adapters implement. It builds
and tests on a host with a C++ compiler alone, with no Pico SDK, lwIP or
operating-system network API. It depends on emb-util and uses House through the
pinned `infra` submodule. This guide covers local commands, layout and
constraints.

The [pinned standard](../infra/standard/README.md) owns engineering and C++
policy.

## Commands

`python3 dev.py check --ci` runs offline gates; `--list` names them.
`python3 dev.py build` configures, clean-builds and tests enabled trees.
`python3 dev.py build --tree host` selects the host tree.
`python3 dev.py gate consumer` builds relocated installed consumers.
`python3 dev.py format --check` and `python3 dev.py lint` run the tool groups.
The [House routes](../infra/agents/AGENTS.md) name the pinned guides.

The matrix maps `HOUSE_MATRIX_PROFILE` to `EMB_HTTP_PROFILE`, whose values are
`default` and `p8-rp2350`; both have host tests and consumer cases.
`HOUSE_MATRIX_SANITIZE=address` or `thread` enables the sanitiser tree.
ThreadSanitizer needs a container that permits its system calls; the
devcontainer starts with `.devcontainer/seccomp.json`, a copy of the profile
emb-util's devcontainer uses, for that reason. Fuzz targets run bounded inputs
through CTest.

## Layout

- `src/http/` holds the service, parser, messages and route table.
- `src/tcp/` holds the transport interface, slot table, deadline scheduler and
  `TransportBase`. It is header-only and names no network stack. Transport
  adapters implement `ITcpTransport` in their own repositories.
- `src/util/` holds `TxRing`. `FixedString`, byte accessors and `HeapWatermark`
  belong to emb-util.
- `src/testing/` holds `FakeTcpTransport` for host tests of the HTTP layer.
- `src/bench/` holds the benchmark routes and the `Platform` interface that an
  adapter implements (AR-14). `tools/bench/bench.py` is the driver; it needs
  an adapter serving the routes, so no gate here runs it.
- `tests/bench/` tests the routes over the fake transport and a fake platform.
- `src/config/` carries sizes and profile definitions as INTERFACE usage
  requirements.
- `src/include/emb_http/emb_http.hpp` is the umbrella header, outside the
  module directories (CXX-13.1).
- `docs/` holds requirements, architecture and usage. Deliberately deferred
  work is in `docs/future-work.md` (EN-03.7).

## Conventions

### House policy

The [pinned engineering standard](../infra/standard/README.md) owns common
rules. The [House routes](../infra/agents/AGENTS.md) name the guides.

### Repo specifics

- Targets take `-Werror` through `emb_http_strict`.
- `docs/technical-specification.md` owns requirements under
  `AR/PR/RR/BR/TR/NR/OR`. A requirement that names a network stack's behaviour
  belongs to the adapter for that stack.
- The [allocation model](architecture.md#allocation) explains the copied-body
  exception (AR-1). A capacity failure is never a truncation;
  [boundary behaviour](architecture.md#boundary-behaviour) maps each one
  to its answer. A protocol tolerance, such as one leading CRLF, needs an RFC
  citation in the specification.
- The [custom-profile guide](usage-guide.md#a-custom-profile) describes
  profiles. An adapter binds its network stack's window and buffer options to
  the profile's sizes with `static_assert`, so the layers cannot drift.
- `BodyMode::STATIC_VIEW` must not be renamed `STATIC`: embedded platform
  headers define that macro, and a host build would not catch the clash.
- Changes land as squash commits, with the title and body taken from the pull
  request.
- `ParseResult` keeps HTTP status codes as its error values. Zero is
  `INCOMPLETE`, so `is_error()` compares against `FIRST_ERROR_STATUS`.
  The service must send the encoded status. The [error model](architecture.md#errors)
  explains why this differs from `emb_util::Result`.
