# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline consistency checks for the three recorded KiCad audits."""

from collections import Counter
import hashlib
import json
import math
from pathlib import Path
import re


BENCH = Path(__file__).resolve().parents[2] / "bench"
PACKET = BENCH / "sweeps" / "2026-12-30_ub1-items-280-279-291-decision-packets"
COLDFIRE = "kit-dev-coldfire-xilinx_5213"
REPEATS = {"video", COLDFIRE, "interf_u", "StickHub", "complex_hierarchy", "pic_programmer"}
DEMOS = REPEATS | {"ecc83-pp", "multichannel_mixer-unrouted"}


def canonical_hash(value):
    payload = json.dumps(value, sort_keys=True, separators=(",", ":")).encode()
    return hashlib.sha256(payload).hexdigest()


def check_hashes(value):
    if isinstance(value, dict):
        for key, child in value.items():
            if key.endswith("sha256") and child is not None:
                for digest in child if isinstance(child, list) else [child]:
                    assert re.fullmatch("[0-9a-f]{64}", digest), key
            check_hashes(child)
    elif isinstance(value, list):
        for child in value:
            check_hashes(child)


def record(item, name):
    data = json.loads((PACKET / f"item{item}_{name}.json").read_text(encoding="utf-8"))
    assert data["schema"] == 1 and data["item"] == item
    assert data["base_commit"] == "2829a362f608ff4308aba81e9cd347aa33ee9af8"
    assert data["kicad_version"] == "10.0.9"
    assert "ub-1" in data["scope"] and "StudyPC" in data["scope"]
    assert data["router_sha256"]
    check_hashes(data)
    return data


def check_drc(drc):
    assert drc["new"] == 0
    assert 0 <= drc["after_import"] <= drc["baseline"]
    assert drc["unconnected"] >= 0


def check_route(route):
    assert 0 <= route["routed"] <= route["total"]
    assert route["vias"] >= 0 and route["expansions"] >= 0
    assert route["ses_sha256"]
    if "wirelength_nm" in route:
        assert type(route["wirelength_nm"]) is int and route["wirelength_nm"] >= 0
    else:
        assert math.isfinite(route["wirelength_mm"]) and route["wirelength_mm"] >= 0


def test_portfolio_frontiers():
    data = record(280, "pareto_29boards")
    assert data["portfolio"] == data["threads"] == 4
    assert data["krt_hydrated"] == 21 and data["krt_pointers"] == 0
    assert data["network_sample"]["external_calls"] == data["network_sample"]["network_syscalls"] == 0
    boards = data["boards"]
    krt = {p.stem for p in (BENCH / "corpus" / "krt").glob("*.kicad_pcb")}
    assert len(krt) == 21 and len(boards) == 29
    assert {b["board"] for b in boards if b["suite"] == "krt"} == krt
    assert {b["board"] for b in boards if b["suite"] == "demo"} == DEMOS
    assert {b["board"] for b in boards if "one_thread" in b} == REPEATS
    assert Counter(str(b["pareto_size"]) for b in boards) == data["distribution"]
    assert data["distribution"] == {"1": 12, "2": 8, "3": 8, "4": 1}
    assert sum(len(b["frontier"]) for b in boards) == data["members"] == 56
    assert sum(b["lower_vias"] for b in boards) == 21
    assert sum(b["higher_completion"] for b in boards) == 9
    for board in boards:
        assert board["source_sha256"] and board["dsn_sha256"]
        default = board["default"]
        auto = board["portfolio_without_pareto"]
        check_route(default)
        check_route(auto)
        assert auto["ses_sha256"] == board["portfolio_with_pareto_sha256"]
        frontier = board["frontier"]
        assert 1 <= len(frontier) == board["pareto_size"] <= 4
        assert len({m["attempt"] for m in frontier}) == len(frontier)
        winners = [m for m in frontier if m["automatic"]]
        assert len(winners) == 1 and winners[0]["attempt"] == board["automatic_attempt"]
        for field in ("routed", "total", "vias", "expansions", "ses_sha256"):
            assert winners[0][field] == auto[field]
        keys = []
        for member in frontier:
            check_route(member)
            check_drc(member["drc"])
            assert member["attempt"] in range(4)
            assert member["total"] == default["total"]
            if member["attempt"] == 0:
                assert member["ses_sha256"] == default["ses_sha256"]
            assert member["delta_routed"] == member["routed"] - default["routed"]
            assert member["delta_vias"] == member["vias"] - default["vias"]
            assert member["delta_routed_vs_automatic"] == member["routed"] - auto["routed"] <= 0
            assert member["delta_vias_vs_automatic"] == member["vias"] - auto["vias"]
            if member["delta_vias_vs_automatic"] < 0:
                assert member["delta_routed_vs_automatic"] < 0
            key = (member["total"] - member["routed"], member["vias"], member["wirelength_nm"])
            # Every possible dominator precedes its target, including duplicate triples.
            assert not any(all(a <= b for a, b in zip(prior, key)) for prior in keys)
            keys.append(key)
        assert keys == sorted(keys)
        assert board["lower_vias"] is any(m["delta_vias"] < 0 for m in frontier)
        assert board["higher_completion"] is any(m["delta_routed"] > 0 for m in frontier)
        if "one_thread" in board:
            repeat = board["one_thread"]
            assert repeat["automatic_sha256"] == auto["ses_sha256"]
            assert repeat["member_sha256"] == [m["ses_sha256"] for m in frontier]
            assert repeat["expansions"] == [m["expansions"] for m in frontier]


def on_segment(marker, start, end):
    # A through via can have a marker on an intermediate layer.
    if start["layer"] == end["layer"] != marker["layer"]:
        return False
    a, b, p = [(v["x_um"], v["y_um"]) for v in (start, end, marker)]
    return math.isclose(math.dist(a, p) + math.dist(p, b), math.dist(a, b), rel_tol=0, abs_tol=1e-7)


def test_read_only_preview():
    data = record(279, "preview_conflicts")
    assert len(data["cases"]) == 5
    assert sum(c["draft"]["conflict_count"] for c in data["cases"]) == 44
    assert {c["board"] for c in data["cases"]} == {COLDFIRE, "interf_u", "StickHub", "video", "stop"}
    # The unmodified CLI writes ordinary legal copper. Only the draft is display-only.
    assert data["ordinary_zero_session_write"] is False
    for case in data["cases"]:
        assert case["pcb_before"] == case["pcb_after"]
        check_drc(case["ordinary_session_drc"])
        ipc = case["ipc"]
        for key in ("input_before", "input_after", "live_before", "live_after", "sentinel", "one_undo", "one_redo"):
            assert re.fullmatch("[0-9a-f]{64}", ipc[key])
        assert ipc["input_before"] == ipc["input_after"]
        assert ipc["live_before"] == ipc["live_after"] == ipc["one_redo"]
        assert ipc["one_undo"] == ipc["sentinel"] != ipc["live_before"]
        assert ipc["buttons"] == ["Close"] and "read-only" in ipc["controller_refusal"]
        assert ipc["exit"] == 2 and case["normal_session_written"] is True
        assert case["strict"] == {"exit": 2, "ses_written": False, "draft_equal": True}
        assert case["rejected"] == {"exit": 64, "ses_written": False}
        assert case["ses_1t_sha256"] == case["ses_4t_sha256"] == case["control_ses_sha256"]
        assert case["preview_1t_sha256"] == case["preview_4t_sha256"]
        draft = case["draft"]
        assert canonical_hash(draft) == case["canonical_draft_sha256"]
        assert draft["apply_allowed"] is False and draft["net"] == case["net"]
        assert draft["source"] != draft["target"] and len(draft["path"]) >= 2
        assert len(draft["markers"]) == draft["conflict_count"] == len(case["measurements"]) > 0
        assert ipc["rows"] == [draft["conflict_count"]]
        for point in draft["path"] + draft["markers"]:
            assert point["layer"] and all(math.isfinite(point[k]) for k in ("x_um", "y_um"))
        for marker, gap in zip(draft["markers"], case["measurements"]):
            path = draft["path"]
            assert any(on_segment(marker, a, b) for a, b in zip(path, path[1:]))
            assert marker["object"] and marker["id"] and gap["rule"]
            assert marker["kind"] in {"short", "clearance", "hole", "keepout", "edge"}
            if marker["kind"] in {"short", "clearance"}:
                assert marker["net"] and marker["net"] != draft["net"]
            assert gap["deficit_um"] > 0
            assert math.isclose(gap["deficit_um"], gap["required_um"] - gap["actual_um"])


def test_corridor_passes():
    data = record(291, "corridor_profile")
    assert data["flags"] == ["--wide-batch", "--profile-nets"]
    assert data["toggle"] == "--profile-corridors"
    assert sorted(b["board"] for b in data["boards"]) == [COLDFIRE, "video-4x"]
    for board in data["boards"]:
        assert board["source_sha256"] and board["dsn_sha256"]
        check_drc(board["drc"])
        runs = board["runs"]
        assert len(runs) == 4
        assert {(r["threads"], r["enabled"]) for r in runs} == {(t, on) for t in (1, 4) for on in (False, True)}
        for key in ("ses_sha256", "expansions", "routed", "total", "vias", "wirelength_mm", "waves_sha256"):
            assert len({r[key] for r in runs}) == 1, key
        assert len({r["corridors_sha256"] for r in runs if r["enabled"]}) == 1
        passes = board["passes"]
        for run in runs:
            check_route(run)
            assert canonical_hash([p["wave_sha256"] for p in passes]) == run["waves_sha256"]
            if run["enabled"]:
                assert canonical_hash([p["corridors_sha256"] for p in passes]) == run["corridors_sha256"]
            assert run["passes"] == len(passes) == 20
            assert run["covered"] == (len(passes) if run["enabled"] else 0)
            assert bool(run["corridors_sha256"]) is run["enabled"]
        assert [p["batches"] for p in passes] == [1] + [4] * 19
        for index, phase in enumerate(passes, 1):
            assert phase["phase"] == f"negotiate {index}"
            assert phase["batches"] == len(phase["wave_sizes"])
            assert phase["nets"] == sum(phase["wave_sizes"])
            assert phase["expansions"] == phase["phase_expansions"]
            for unit in ("expansions", "searches"):
                assert phase[unit] == sum(phase[f"{k}_{unit}"] for k in ("corridor", "window", "full_board")) > 0
