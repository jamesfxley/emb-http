# SPDX-License-Identifier: MIT
"""The bench driver's verdicts and baseline selection (AR-14, PR-1, PR-9)."""

import importlib.util
import json
from pathlib import Path

import pytest

SPEC = importlib.util.spec_from_file_location(
    "emb_http_bench",
    Path(__file__).resolve().parents[2] / "tools/bench/bench.py",
)
bench = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(bench)

NA = bench.NOT_APPLICABLE
NM = bench.NOT_MEASURED
INFO = {"board": "pico2_w", "profile": "p8-rp2350", "build_type": "Release"}
DEBUG = {**INFO, "build_type": "Debug"}


@pytest.mark.parametrize(
    ("checks", "expected"),
    [
        ((True, True), True),
        ((True, False), False),
        ((0, True), False),
        ((True, NA), True),
        ((False, NM), False),
        ((NA, NA), NA),
        ((NA, NM), NM),
        ((NM,), NM),
    ],
)
def test_verdict(checks, expected):
    assert bench.verdict(*checks) == expected


@pytest.mark.parametrize(
    ("stats", "expected"),
    [
        ({"free_heap_bytes": 0}, 0),
        ({"uptime_ms": 1}, NA),
        ({}, NA),
        (None, NA),
    ],
)
def test_supplied(stats, expected):
    assert bench.supplied(stats, "free_heap_bytes") == expected


def test_alloc_failure_deltas():
    before = {
        "alloc_failures": 1,
        "heap": {"err": 2},
        "rx_buffer_pool": {"err": 0},
        "tx_segment_pool": {},
        "connection_pool": {"err": 0},
        "tcp": {"memerr": 4},
    }
    after = {
        "alloc_failures": 4,
        "heap": {"err": 7},
        "rx_buffer_pool": {"err": 11},
        "tx_segment_pool": {"err": 13},
        "connection_pool": {"err": 9},
        "tcp": {"memerr": 21},
    }
    assert bench.transport_alloc_failures(before, after) == {
        "alloc_failures": 3,
        "heap.err": 5,
        "rx_buffer_pool.err": 11,
        "tx_segment_pool.err": 13,
        "tcp.memerr": 17,
    }


@pytest.mark.parametrize("group", ["heap", "tcp"])
def test_a_pool_either_read_omits_is_left_out(group):
    full = {"alloc_failures": 0, group: {"err": 1, "memerr": 1}}
    bare = {"alloc_failures": 0}
    assert bench.transport_alloc_failures(full, bare) == {"alloc_failures": 0}
    assert bench.transport_alloc_failures(bare, full) == {"alloc_failures": 0}


@pytest.mark.parametrize(
    ("before", "after"),
    [
        (None, {"alloc_failures": 0}),
        ({"alloc_failures": 0}, None),
        ({}, {"alloc_failures": 0}),
        ({"alloc_failures": 0}, {}),
    ],
)
def test_a_failed_allocation_read_fails_its_check(before, after):
    failures = bench.transport_alloc_failures(before, after)
    assert failures is None
    assert bench.transport_alloc_verdict(failures) is False
    assert bench.verdict(bench.transport_alloc_verdict(failures)) is False


@pytest.mark.parametrize(
    ("failures", "expected"),
    [
        ({"alloc_failures": 0}, True),
        ({"alloc_failures": 0, "tcp.memerr": 5}, True),
        ({"alloc_failures": 1}, False),
        ({"alloc_failures": 0, "heap.err": 1}, False),
        (None, False),
    ],
)
def test_alloc_verdict(failures, expected):
    assert bench.transport_alloc_verdict(failures) is expected


@pytest.mark.parametrize(
    ("failures", "expected"),
    [
        ({"alloc_failures": 0, "tcp.memerr": 0}, 0),
        ({"alloc_failures": 0, "tcp.memerr": 3}, 3),
        ({"alloc_failures": 0}, None),
        (None, None),
    ],
)
def test_recorded_memerr(failures, expected):
    assert bench.recorded_memerr(failures) == expected


@pytest.mark.parametrize(
    ("info", "names", "expected"),
    [
        (INFO, ["pico2_w-v0.3-p8-rp2350.json"], "pico2_w-v0.3-p8-rp2350.json"),
        (
            DEBUG,
            ["pico2_w-v0.3-p8-rp2350-debug.json"],
            "pico2_w-v0.3-p8-rp2350-debug.json",
        ),
        (
            INFO,
            [
                "pico2_w-v0.9-p8-rp2350.json",
                "pico2_w-v0.10-p8-rp2350.json",
                "pico2_w-v0.2-p8-rp2350.json",
            ],
            "pico2_w-v0.10-p8-rp2350.json",
        ),
        (
            INFO,
            ["pico2_w-v1.0-p8-rp2350.json", "pico2_w-v0.12-p8-rp2350.json"],
            "pico2_w-v1.0-p8-rp2350.json",
        ),
        (
            {**INFO, "profile": "default"},
            ["pico2_w-v0.3-default.json"],
            "pico2_w-v0.3-default.json",
        ),
    ],
)
def test_newest_matching_baseline(info, names, expected):
    assert bench.newest_baseline(names, info) == expected
    assert bench.newest_baseline(names[::-1], info) == expected


@pytest.mark.parametrize(
    ("info", "name"),
    [
        (INFO, "pico2w-p8rp2350.json"),
        (INFO, "pico2_w-p8-rp2350.json"),
        (INFO, "pico_w-v0.3-p8-rp2350.json"),
        (INFO, "pico2_w-v0.3-default.json"),
        (INFO, "pico2_w-v0.3-p8-rp2350-debug.json"),
        (DEBUG, "pico2_w-v0.3-p8-rp2350.json"),
        (DEBUG, "pico2_w-v0.3-p8-rp2350-debug-t5.json"),
        (INFO, "pico2_w-v1-p8-rp2350.json"),
        (INFO, "pico2_w-v1.2.3-p8-rp2350.json"),
        (INFO, "pico2_w-v0.3-p8-rp2350.json.bak"),
        (INFO, "pico2_w-v0.3-p8-rp2350xjson"),
        (INFO, "old-pico2_w-v0.3-p8-rp2350.json"),
        ({**INFO, "board": "pico.*"}, "pico2_w-v0.3-p8-rp2350.json"),
        ({**INFO, "profile": "p8.rp2350"}, "pico2_w-v0.3-p8-rp2350.json"),
    ],
)
def test_other_names_do_not_match(info, name):
    assert bench.newest_baseline([name], info) is None


def test_regular_expression_characters_match_themselves():
    info = {**INFO, "board": "a+b (x)"}
    name = "a+b (x)-v0.3-p8-rp2350.json"
    assert bench.newest_baseline([name], info) == name


def write_baseline(directory, name, p50_ms, **changes):
    document = {
        "format_version": bench.FORMAT_VERSION,
        "conditions": bench.run_conditions(INFO),
        "results": {"t1": {"p50_ms": p50_ms}},
        **changes,
    }
    (directory / name).write_text(json.dumps(document), encoding="utf-8")


def compare(directory, info=INFO):
    return bench.history_comparison({"t1": {"p50_ms": 3.0}}, info, directory)


def test_history_compares_with_the_newest_release(tmp_path):
    write_baseline(tmp_path, "pico2_w-v0.9-p8-rp2350.json", 1.0)
    write_baseline(tmp_path, "pico2_w-v0.10-p8-rp2350.json", 2.0)
    assert compare(tmp_path) == {
        "file": "pico2_w-v0.10-p8-rp2350.json",
        "figures": {
            "/t1/p50_ms": {"measured": 3.0, "reference": 2.0, "change_percent": 50.0},
        },
    }


@pytest.mark.parametrize(
    ("info", "expected"),
    [
        (INFO, "pico2_w-v<major>.<minor>-p8-rp2350.json"),
        (DEBUG, "pico2_w-v<major>.<minor>-p8-rp2350-debug.json"),
    ],
)
def test_history_without_a_match_names_what_it_looked_for(tmp_path, info, expected):
    write_baseline(tmp_path, "pico2w-p8rp2350.json", 1.0)
    assert compare(tmp_path, info) == {"unavailable": f"no {expected} in {tmp_path}"}


@pytest.mark.parametrize("make", [False, True])
def test_history_of_an_unreadable_directory(tmp_path, make):
    directory = tmp_path / "baselines"
    if make:
        directory.write_text("a file, not a directory", encoding="utf-8")
    reason = compare(directory)["unavailable"]
    assert str(directory) in reason
    assert "pico2_w-v<major>.<minor>-p8-rp2350.json" in reason


@pytest.mark.parametrize("missing", ["board", "profile"])
def test_history_needs_the_board_and_profile(tmp_path, missing):
    info = {key: value for key, value in INFO.items() if key != missing}
    write_baseline(tmp_path, "None-v0.3-p8-rp2350.json", 1.0)
    write_baseline(tmp_path, "pico2_w-v0.3-None.json", 1.0)
    assert compare(tmp_path, info) == {
        "unavailable": "/info reports no board or profile",
    }


def test_history_without_a_directory():
    assert compare(None) == {"unavailable": "no --baseline-dir given"}


@pytest.mark.parametrize(
    ("changes", "reason"),
    [
        ({"format_version": 3}, "baseline format_version is 3, expected one of"),
        ({"conditions": {"board": "other"}}, "reference conditions differ"),
    ],
)
def test_history_names_the_file_it_cannot_compare(tmp_path, changes, reason):
    name = "pico2_w-v0.3-p8-rp2350.json"
    write_baseline(tmp_path, name, 1.0, **changes)
    comparison = compare(tmp_path)
    assert comparison["file"] == name
    assert comparison["unavailable"].startswith(reason)


def test_history_reports_a_damaged_file(tmp_path):
    name = "pico2_w-v0.3-p8-rp2350.json"
    (tmp_path / name).write_text("{", encoding="utf-8")
    comparison = compare(tmp_path)
    assert comparison["file"] == name
    assert "unavailable" in comparison


@pytest.mark.parametrize("version", [None, 1, 2])
def test_history_compares_each_comparable_version(tmp_path, version):
    name = "pico2_w-v0.3-p8-rp2350.json"
    document = {
        "conditions": bench.run_conditions(INFO),
        "results": {"t1": {"p50_ms": 2.0}},
    }
    if version is not None:
        document["format_version"] = version
    (tmp_path / name).write_text(json.dumps(document), encoding="utf-8")
    assert compare(tmp_path)["figures"]["/t1/p50_ms"]["reference"] == 2.0


def test_history_gives_no_percentage_of_a_zero_reference(tmp_path):
    write_baseline(tmp_path, "pico2_w-v0.3-p8-rp2350.json", 0)
    assert compare(tmp_path)["figures"]["/t1/p50_ms"] == {
        "measured": 3.0,
        "reference": 0,
        "change_percent": None,
    }
