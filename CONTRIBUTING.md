# Contributing

Read the [pinned engineering standard](infra/standard/README.md), whose `EN-` IDs
describe the common requirements. `python3 dev.py check` runs every gate that
applies (`py -3 dev.py check` on Windows). Run it against the final change and
report what it printed; an unavailable check is not a pass (EN-01.8).
The Python tests of the bench driver are not one of its gates. CI runs them, and
locally they run after `python3 dev.py toolchain install --profile tests`:
`python3 dev.py toolchain run pytest -W error`.

Initialise pinned dependencies with `git submodule update --init --recursive`.
Develop on a branch and open a pull request; fork first if you lack write
access. Respect the protection on main. A branch with an issue begins with its
number, followed by a descriptive lowercase slug. Follow
[EN-07.2 to EN-07.4](infra/standard/engineering/07-version-control.md) for
commit subjects, bodies, trailers and issue references. A reviewed change lands
as one squash commit. The merger keeps its subject exactly the pull request
title, removing anything GitHub appends, and writes its body as the change's
argument (`EN-07.3`).

Warnings and lint findings block. The suppression procedure is
[EN-00.3 to EN-00.7](infra/standard/engineering/00-conformance.md). Change
behaviour, its specification and its tests together, with stable requirement
IDs. Keep documents about the current state. Source files carry the SPDX
identifier for the [licence](LICENSE).

A pull request states its verification by level, as its template asks
(`EN-07.8`): host, target build and device, each with what ran and what it
printed, or "Not run" with the reason and what it leaves unverified. The target
build is the Cortex-M33 cross build (AR-15). The repository has no device
suite, so the device level is "Not run", and a change to behaviour that a
transport adapter relies on says what it leaves unverified there. This
repository has the benchmark routes and driver but no target to run them on, so
it measures no figure on a device. A change that claims or risks such a figure
says that the figure is unverified here (`EN-06.10`).

Issue titles state an observable fact, without type prefixes. Discuss substantial
changes before implementation, and record deliberately deferred work in
`docs/future-work.md` (`EN-03.7`); the tracker holds defects. Security-sensitive
reports follow [SECURITY.md](SECURITY.md).
