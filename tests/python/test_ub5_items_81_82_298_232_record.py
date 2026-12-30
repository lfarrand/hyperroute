# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline integrity checks for the pinned ub-5 qualification record."""

import hashlib
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SWEEP = ROOT / "bench/sweeps/2026-12-30_ub5-items-81-82-298-232-qual"
DATA = json.loads((SWEEP / "results.json").read_text(encoding="utf-8"))
DEMOS = {
    "ecc83-pp", "interf_u", "pic_programmer", "StickHub", "complex_hierarchy",
    "multichannel_mixer-unrouted", "kit-dev-coldfire-xilinx_5213", "video",
}


def check_hash(value):
    assert re.fullmatch("[a-f0-9]{64}", value)


def test_scope_and_hydration():
    assert DATA["schema"] == 1
    assert DATA["base"] == "2829a362f608ff4308aba81e9cd347aa33ee9af8"
    assert DATA["host"] == "ub-5" and DATA["kicad"] == "10.0.9"
    assert "no StudyPC speed claim" in DATA["scope"]
    inputs = DATA["inputs"]
    for group, count in (("krt", 21), ("large", 6)):
        paths = list((ROOT / "bench/corpus" / group).rglob("*.kicad_pcb"))
        assert len(paths) == count
        assert {p.stem for p in paths} == {n for n, v in inputs.items() if v["group"] == group}
        for path in paths:
            board = path.read_bytes()
            assert board.lstrip().startswith(b"(kicad_pcb")
            assert inputs[path.stem]["pcb_sha256"] == hashlib.sha256(board).hexdigest()
    assert len(inputs) == 37
    assert {n for n, v in inputs.items() if v["group"] == "demo"} == DEMOS
    assert {n for n, v in inputs.items() if v["group"] == "tile"} == {"video-4x", "video-8x"}
    for source in inputs.values():
        assert source["hydration"] == "hydrated"
        check_hash(source["pcb_sha256"])
        if source["project_sha256"] is not None:
            check_hash(source["project_sha256"])


def check_case(case, threads):
    assert case["kicad"] == "10.0.9"
    assert case["new_violations"] == 0
    assert 0 <= case["routed_errors"] <= case["baseline_errors"]
    assert 0 <= case["routed"] <= case["connections"]
    assert case["vias"] >= 0 and case["track_mm"] >= 0
    assert type(case["expansions"]) is int and case["expansions"] >= 0
    runs = case["runs"]
    assert [r["threads"] for r in runs] == threads
    assert len({r["ses_sha256"] for r in runs}) == 1
    assert case["peak_rss_mib"] == round(max(r.get("peak_rss_kib", 0) for r in runs) / 1024, 3)
    assert case["peak_rss_mib"] > 0
    for run in runs:
        check_hash(run["ses_sha256"])
        assert run["stopped_early"] is False
        assert run["internal_violations"] == run["dropped_nets"] == 0
        assert run["expansions"] == case["expansions"]


def test_partial_rnd_screen():
    screen = DATA["item81"]
    assert set(screen) == {"status", "video", "tile_baselines", "note"}
    assert screen["status"] == "partial"
    pair = screen["video"]
    for mode in ("default", "rnd"):
        case = pair[mode]
        check_case(case, [1, 4])
        assert "median_16t_s" not in case
        assert (case["routed"], case["connections"]) == (1434, 1458)
        assert case["runs"][0]["ses_sha256"] == pair["default"]["runs"][0]["ses_sha256"]
    assert pair["default"]["runs"][0] == DATA["item82"]["video"]["default"]["runs"][1]
    assert pair["default"]["expansions"] == 1_003_230_893
    assert pair["rnd"]["expansions"] == 1_057_598_784
    assert pair["delta_routed"] == 0
    endgame = pair["rnd"]["rnd_endgame"]
    assert endgame["rnd_decompose"] is True
    assert endgame["rnd_regions"] == endgame["rnd_portals_placed"] == 0


def test_interrupted_defaults_have_no_route_results():
    event = DATA["interruption"]
    assert (event["source"], event["signal"]) == ("systemd-oomd", "SIGKILL")
    assert (event["host_mem_total_kib"], event["host_swap_total_kib"]) == (27_990_820, 8_388_604)
    assert (event["user_service_pressure_pct"], event["pressure_limit_pct"]) == (83.97, 50.0)
    assert event["above_limit_seconds_gt"] == 20 and event["reclaim_activity"]
    assert event["agent_scope_memory_peak"] == "15.7G"
    attempts = event["attempts"]
    assert sorted((a["board"], a["threads"]) for a in attempts) == [
        ("jetson-agx-thor-baseboard", 16), ("video-4x", 1), ("video-8x", 1),
    ]
    for attempt in attempts:
        assert set(attempt) == {"board", "mode", "threads", "last_watchdog"}
        assert attempt["mode"] == "default" and attempt["last_watchdog"].startswith("watchdog:")


def test_conflict_repair():
    krt = {n for n, v in DATA["inputs"].items() if v["group"] == "krt"}
    assert set(DATA["item82"]) == DEMOS | krt
    pairs = DATA["item82"]
    assert sum(p["default"]["connections"] for p in pairs.values()) == 7523
    assert sum(p["default"]["routed"] for p in pairs.values()) == 6729
    assert {n: p["delta_routed"] for n, p in pairs.items() if p["delta_routed"]} == {
        "StickHub": 1, "fb_t2q_human": 1,
    }
    for key, total in (("zone_solves", 62), ("cdcl_calls", 252), ("cores", 60), ("commits", 2)):
        assert sum(p["repair"]["solver"][key] for p in pairs.values()) == total
    for pair in pairs.values():
        for mode in ("default", "repair"):
            check_case(pair[mode], [16, 1])
        assert pair["default"]["connections"] == pair["repair"]["connections"]
        assert pair["delta_routed"] == pair["repair"]["routed"] - pair["default"]["routed"]
        solver = pair["repair"]["solver"]
        assert all(type(x) is int and x >= 0 for x in solver.values())
        assert solver["commits"] <= solver["zones"] <= solver["zone_solves"]
        assert solver["cores"] + solver["commits"] <= solver["cdcl_calls"]


def test_baselines_only():
    large = DATA["item232"]
    assert large["status"] == "hydration_and_baselines_only"
    assert large["routes"] == {}
    for group, records in (("large", large["baselines"]), ("tile", DATA["item81"]["tile_baselines"])):
        assert set(records) == {n for n, v in DATA["inputs"].items() if v["group"] == group}
        for baseline in records.values():
            assert set(baseline) == {"dsn_sha256", "unconnected", "baseline_errors"}
            check_hash(baseline["dsn_sha256"])
            assert baseline["unconnected"] > 0 and baseline["baseline_errors"] >= 0
    assert sum(b["unconnected"] for b in large["baselines"].values()) == 14_444
    assert sum(b["baseline_errors"] for b in large["baselines"].values()) == 34


def test_offline():
    trace = DATA["network"]
    assert (trace["board"], trace["threads"]) == ("ecc83-pp", 1)
    assert trace["network_syscalls"] == trace["external_syscalls"] == 0
    assert trace["ses_sha256"] == DATA["item82"][trace["board"]]["default"]["runs"][1]["ses_sha256"]


def test_perf_fallback():
    perf = DATA["item298"]
    raw = (SWEEP / "perf_screen.txt").read_bytes().replace(b"\r\n", b"\n")
    assert perf["raw_sha256"] == hashlib.sha256(raw).hexdigest()
    assert perf["pmu"] == "permission_denied" and perf["perf_event_paranoid"] == 4
    assert raw.count(b"perf_event_paranoid setting is 4") == 4
    assert len(perf["samples"]) == 4
    assert {(s["board"], s["threads"]) for s in perf["samples"]} == {
        (board, t) for board in ("video", "kit-dev-coldfire-xilinx_5213") for t in (1, 16)
    }
    sections = raw.decode().split("## ")[1:]
    assert len(sections) == len(perf["samples"])
    for sample, section in zip(perf["samples"], sections):
        assert section.splitlines()[0] == f'{sample["board"]} {sample["threads"]}t'
        lines = {line.strip() for line in section.splitlines()}
        for label, key in (
            ("Maximum resident set size (kbytes)", "peak_rss_kib"),
            ("Minor (reclaiming a frame) page faults", "minor_faults"),
            ("Major (requiring I/O) page faults", "major_faults"),
            ("Voluntary context switches", "voluntary_switches"),
            ("Involuntary context switches", "involuntary_switches"),
        ):
            assert f"{label}: {sample[key]}" in lines
        runs = DATA["item82"][sample["board"]]["default"]["runs"]
        run = next(r for r in runs if r["threads"] == sample["threads"])
        for key in ("ses_sha256", "peak_rss_kib", "minor_faults", "major_faults",
                    "voluntary_switches", "involuntary_switches"):
            assert sample[key] == run[key]
