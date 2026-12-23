# emb-http

This repository is the portable C++20 HTTP/1.1 server core that transport
adapters drive. It builds and tests on a host, and cross-builds for a
Cortex-M33, with no Pico SDK or network stack. Its `house.toml` selects the
pinned platform and package modes. Read README.md, CONTRIBUTING.md and
docs/README.md before work.

Done means `python3 dev.py check` and
`python3 dev.py toolchain run pytest -W error` pass against the final state and
the final diff is reviewed. Run `python3 dev.py toolchain install --profile tests`
once before the tests. Use `py -3 dev.py check` on Windows where installed.
`python3 dev.py check --list` names applicable gates; `--all` adds online checks.
Warnings fail. Report unavailable checks as missing evidence, never as passes.

| Work | Read from the repository root |
|---|---|
| Shared working agreements | `infra/agents/AGENTS.md` |
| Engineering rules, any language | `infra/guides/engineering-standard/SKILL.md` |
| C/C++ | `infra/guides/cxx-standard/SKILL.md` |
| C++ tests | `infra/guides/cxx-testing/SKILL.md` |
| CMake, toolchains and installed packages | `infra/guides/cxx-build-and-toolchain/SKILL.md` |
| New repositories | `infra/guides/new-repo/SKILL.md` |
| Every ready diff | `infra/guides/review/SKILL.md` |
| Local invariants | `docs/orientation.md` |
| Requirements and pass criteria | `docs/technical-specification.md` |
| Implementation structure | `docs/architecture.md` |
| Document routing | `docs/README.md` |

Keep this repository's purpose, done command and routing pointers in its
AGENTS.md. Keep family-wide facts in family documentation. Machine notes live in
`local.md` in your House config directory; `python3 dev.py context` prints where
that is. Extend the platform only through its declared configuration and
`house.api`; do not edit pinned or synced files. Initialise recursive submodules
before checks. Use pinned guide links, not installed copies. Document public
installed module targets separately from internal exports. Commit subjects and
trailers follow EN-07.2 and EN-07.4 in
`infra/standard/engineering/07-version-control.md`. The working agreements'
approval boundaries apply.

never create `CLAUDE.md` or `CLAUDE.local.md`
