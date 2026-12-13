#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for plan item 12's Stage 1 validator (`summarize_stage1.py`) using producer-shaped
fixtures matching tools/bench.py, tools/kicad_roundtrip.py, and tools/determinism.py."""
import copy
import hashlib
import importlib.util
import json
import os
import sys
from pathlib import Path
import tempfile
import unittest
from unittest import mock


ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCRIPT = os.path.join(
    ROOT,
    "bench",
    "sweeps",
    "2026-11-23_item12-conflict-coloring-design",
    "summarize_stage1.py",
)
spec = importlib.util.spec_from_file_location("summarize_stage1", SCRIPT)
S1 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(S1)


def session_bytes(board):
    return f"(session {board}.ses\n  (base_design {board}.dsn)\n  (routes))\n".encode()


EXPECTED = {"checked_out_sha": "2" * 40, "pr_head_sha": "2" * 40, "pr_base_sha": "3" * 40,
            "event_name": "pull_request", "ref": "refs/pull/99/merge", "run_id": "45247418952",
            "boards_sha256": "13e8d30b2c324d550f98cd0dfced4282612afea9e7cc59590f46b4ef602c4848",
            "binary_sha256": "a" * 64, "compiler": "g++ (Ubuntu 13.3.0) 13.3.0"}


def _sha(seed):
    return (seed * 64)[:64]


def _make_router_report(mode, board, exp_scale=1.0, unrouted_details=None, solo_exp=0, fallback=False):
    """Build a producer-shaped hyperroute --report --profile-nets JSON object."""
    unrouted_details = unrouted_details or []
    missing_tot = sum(d["missing"] for d in unrouted_details)
    conns = 100
    routed = conns - missing_tot

    cols = [
        "order", "net", "batch", "x0", "y0", "x1", "y1",
        "expansions", "solo_expansions", "solo", "inside", "complete",
        "read", "route_old", "route_new",
    ]
    # 16 nets in pass 1 and pass 2 so 8 workers can achieve high scaling when batched together.
    # For default mode (-1), put each net in its own batch (low parallelism); for mode >= 0,
    # put all 16 in 1 color batch (mode 1) or 2 color batches of 8 (mode 0, 2, 3, 4).
    p1_nets = []
    p2_nets = []
    unit = int(round(1000 * exp_scale))
    for i in range(16):
        b1 = i if mode < 0 else 0
        s1 = solo_exp if (mode < 0 and i == 0) else 0
        p1_nets.append([i, i, b1, 0, 0, 10, 10, unit, s1, s1 > 0, True, True, [0, 0, 10, 10], [0, 0, -1, -1], [0, 0, 10, 10]])
        b2 = i if mode < 0 else (0 if mode == 1 else (i % 2))
        p2_nets.append([i, i, b2, 0, 0, 10, 10, unit, 0, False, True, True, [0, 0, 10, 10], [0, 0, 10, 10], [0, 0, 10, 10]])

    p1_exp = sum(r[7] + r[8] for r in p1_nets)
    p2_exp = sum(r[7] + r[8] for r in p2_nets)
    if mode < 0:
        cg1 = {"edges": 0, "cut": 0, "colors": 0, "fallback": False}
        cg2 = {"edges": 0, "cut": 0, "colors": 0, "fallback": False}
        b1_cnt, b2_cnt = 16, 16
    elif fallback:
        cg1 = {"edges": 0, "cut": 0, "colors": 1, "fallback": False}
        cg2 = {"edges": 0, "cut": 0, "colors": 0, "fallback": True}
        b1_cnt, b2_cnt = 1, 16
    elif mode == 1:
        cg1 = {"edges": 0, "cut": 0, "colors": 1, "fallback": False}
        cg2 = {"edges": 12, "cut": 0, "colors": 1, "fallback": False}
        b1_cnt, b2_cnt = 1, 1
    else:
        cg1 = {"edges": 0, "cut": 0, "colors": 1, "fallback": False}
        cg2 = {"edges": 12, "cut": 12, "colors": 2, "fallback": False}
        b1_cnt, b2_cnt = 1, 2

    phases = [
        {
            "phase": "negotiate 1",
            "searches": 32,
            "expansions": p1_exp,
            "batches": b1_cnt,
            "batched_nets": 16,
            "pool_tasks": 16,
            "at_once_nets": 0,
            "pool_stolen": 0,
            "conflict_graph": cg1,
            "net_columns": cols,
            "nets": p1_nets,
        },
        {
            "phase": "negotiate 2",
            "searches": 32,
            "expansions": p2_exp,
            "batches": b2_cnt,
            "batched_nets": 16,
            "pool_tasks": 16,
            "at_once_nets": 0,
            "pool_stolen": 0,
            "conflict_graph": cg2,
            "net_columns": cols,
            "nets": p2_nets,
        },
    ]
    return {
        "connections": conns,
        "connections_routed": routed,
        "expansions": p1_exp + p2_exp,
        "searches": 64,
        "stopped_early": False,
        "workers": 8,
        "unrouted_nets": [d["net"] for d in unrouted_details],
        "unrouted_details": unrouted_details,
        "phases": phases,
    }


def _make_bench_row(label, mode, board, exp_scale=1.0, unrouted_details=None, unconnected_nets=None,
                    new_violations=None, solo_exp=0, fallback=False):
    rep = _make_router_report(mode, board, exp_scale=exp_scale, unrouted_details=unrouted_details,
                              solo_exp=solo_exp, fallback=fallback)
    unconnected_nets = unconnected_nets if unconnected_nets is not None else {
        S1.plain_net_name(d["net"]): d["missing"] for d in (unrouted_details or [])
    }
    prefix = f"stage1-out/{label}/{board}"
    rep.update(input=prefix + ".dsn", output=prefix + ".ses", off_board_pads=[], pins_not_found=[])
    open_cnt = sum(unconnected_nets.values())
    conns = rep["connections"]
    routed = conns - open_cnt
    new_violations = list(new_violations or [])
    return {
        "board": board,
        "label": label,
        "router_kind": "hyperroute",
        "router_exit": 0 if open_cnt == 0 else 2,
        "route_seconds": 1.23,
        "timed_out": False,
        "pour_nets": [],
        "unrouted_baseline": {"violations": 0, "signatures": [], "violation_types": {},
                              "unconnected": conns, "unconnected_nets": {"SIG/A": conns},
                              "report": prefix + ".unrouted.drc.json"},
        "drc": {
            "violations": len(new_violations),
            "violation_types": {},
            "signatures": list(new_violations),
            "unconnected": open_cnt,
            "unconnected_nets": unconnected_nets,
            "report": prefix + ".routed.drc.json",
        },
        "new_violations": new_violations,
        "score": {"routed": routed, "connections": conns, "unconnected": open_cnt, "percent": round(100.0 * routed / conns, 1), "off_board": 0},
        "off_board": {"connections": 0, "pads": [], "router_agrees": True, "only_kicad": [], "only_router": []},
        "class_width_issues": [],
        "open_not_reported": [],
        "router": rep,
    }


def _write_clean_fixture(root, overrides=None):
    """Write a complete, valid 6-variant producer-shaped Stage 1 artifact directory."""
    overrides = overrides or {}
    Path(root, "trusted.json").write_text(json.dumps(EXPECTED))
    boards_meta = {
        b: {
            "board_sha256": _sha(str(i + 1)),
            "project_sha256": _sha("a"),
            "dru_sha256": None,
            "project_rules": ["--edge-clearance-um", "300"],
        }
        for i, b in enumerate(S1.BOARDS)
    }
    for label, mode in S1.VARIANTS:
        vdir = os.path.join(root, f"item12-stage1-{label}")
        os.makedirs(os.path.join(vdir, "stage1-out", label), exist_ok=True)
        opts = ["--profile-nets", "--max-scratch-mb", "8192", "--conflict-color", str(mode)]
        meta = {
            "label": label,
            "conflict_color": mode,
            **EXPECTED,
            "kicad_version": "10.0.8",
            "kicad_packages_sha": "ae141b87213936c3b8d472889a5ad0f48c2a652a",
            "matched_options": list(opts),
            "determinism_options": list(opts),
            "boards": copy.deepcopy(boards_meta),
            "session_sha256": {b: hashlib.sha256(session_bytes(b)).hexdigest() for b in S1.BOARDS},
        }
        rows = []
        for b in S1.BOARDS:
            unr = [{"net": "SIG{slash}A", "missing": 1, "reasons": ["boxed in"]}] if b == "video" else []
            row = _make_bench_row(label, mode, b, unrouted_details=unr)
            rows.append(row)
        det = {
            "rows": [
                {
                    "board": b,
                    "ok": True,
                    "sha256": hashlib.sha256(session_bytes(b)).hexdigest(),
                    "connections_routed": next(r["router"]["connections_routed"] for r in rows if r["board"] == b),
                    "expansions": next(r["router"]["expansions"] for r in rows if r["board"] == b),
                    "searches": next(r["router"]["searches"] for r in rows if r["board"] == b),
                }
                for b in S1.DETERMINISM_BOARDS
            ],
            "failures": [],
        }

        if label in overrides:
            overrides[label](meta, rows, det, vdir)

        with open(os.path.join(vdir, f"meta-{label}.json"), "w", encoding="utf-8") as f:
            json.dump(meta, f)
        with open(os.path.join(vdir, f"stage1-{label}.json"), "w", encoding="utf-8") as f:
            json.dump(rows, f)
        with open(os.path.join(vdir, f"determinism-{label}.json"), "w", encoding="utf-8") as f:
            json.dump(det, f)
        for r in rows:
            directory = Path(vdir, "stage1-out", label)
            board = r["board"]
            (directory / (board + ".ses")).write_bytes(session_bytes(board))
            for key, suffix in (("unrouted_baseline", ".unrouted.drc.json"), ("drc", ".routed.drc.json")):
                drc = r[key]
                native = {"source": board + (".kicad_pcb" if key == "unrouted_baseline" else ".routed.kicad_pcb"),
                          "coordinate_units": "mm", "included_severities": ["error"], "kicad_version": "10.0.8",
                          "violations": [{"type": sig.split("|")[0], "items": [
                    {"uuid": item} for item in sig.split("|")[1:]]} for sig in drc["signatures"]],
                          "unconnected_items": [{"items": [{"description": f"Pad [{net}]"}]}
                                                for net, n in drc["unconnected_nets"].items() for _ in range(n)]}
                (directory / (board + suffix)).write_text(json.dumps(native), encoding="utf-8")
            if isinstance(r.get("router"), dict):
                rpath = os.path.join(vdir, "stage1-out", label, f"{r['board']}.route.json")
                with open(rpath, "w", encoding="utf-8") as f:
                    json.dump(r["router"], f)


class Stage1ValidatorTests(unittest.TestCase):
    def test_clean_six_variant_run_advances_and_reads_real_determinism_schema(self):
        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d)
            summary, md, rc = S1.summarize(d, EXPECTED)
            self.assertEqual(rc, 0, msg=summary["evidence_errors"])
            self.assertEqual(summary["status"], "PASS_ADVANCE")
            self.assertEqual(summary["evidence_errors"], [])
            self.assertEqual(summary["candidate_verdicts"]["cc2"]["decision"], "ADVANCE_TO_PC_TIMING")
            self.assertIn("PASS", md)
            # Same-candidate 8w vs 1w (E_8 = 8.0 on 16 equal nets across 1 or 2 batches)
            self.assertAlmostEqual(summary["sensitivity_video"]["cc2"]["e8_lag_raw"], 8.0, places=6)

    def test_swapped_net_loss_caught_at_unchanged_aggregate_routed_count(self):
        def mutate_cc2(meta, rows, det, vdir):
            for r in rows:
                if r["board"] == "video":
                    # Swap missing connection from SIG/A -> SIG/B: still 99/100 (delta = 0)!
                    r["router"]["unrouted_details"] = [{"net": "SIG{slash}B", "missing": 1, "reasons": ["no room"]}]
                    r["router"]["unrouted_nets"] = ["SIG{slash}B"]
                    r["drc"]["unconnected_nets"] = {"SIG/B": 1}

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc2": mutate_cc2})
            summary, md, rc = S1.summarize(d, EXPECTED)
            # Evidence is valid (exit 0), but cc2 MUST be rejected for swapped-net loss!
            self.assertEqual(rc, 0)
            self.assertEqual(summary["results"]["cc2"]["video"]["delta_routed_kicad"], 0)
            self.assertEqual(summary["results"]["cc2"]["video"]["router_lost_nets"], {"SIG/B": 1})
            self.assertEqual(summary["results"]["cc2"]["video"]["kicad_lost_nets"], {"SIG/B": 1})
            self.assertEqual(summary["candidate_verdicts"]["cc2"]["decision"], "DO_NOT_ADVANCE")
            self.assertTrue(any("SIG/B" in s for s in summary["candidate_verdicts"]["cc2"]["reasons"]))

    def test_new_drc_violation_rejects_candidate_with_signature_and_exits_zero(self):
        def mutate_cc3(meta, rows, det, vdir):
            for r in rows:
                if r["board"] == "interf_u":
                    r["new_violations"] = ["clearance|NET_A|NET_B"]
                    r["drc"]["violation_types"] = {"clearance": 1}
                    r["drc"]["violations"] = 1
                    r["drc"]["signatures"] = ["clearance|NET_A|NET_B"]

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc3": mutate_cc3})
            summary, _, rc = S1.summarize(d, EXPECTED)
            self.assertEqual(rc, 0)
            self.assertEqual(summary["candidate_verdicts"]["cc3"]["decision"], "DO_NOT_ADVANCE")
            self.assertTrue(any("clearance|NET_A|NET_B" in s for s in summary["candidate_verdicts"]["cc3"]["reasons"]))

    def test_determinism_failure_fails_closed_and_writes_reports(self):
        def mutate_cc1(meta, rows, det, vdir):
            det["rows"][0]["ok"] = False
            det["failures"] = ["pic_programmer: 8t-a vs 1t session sha256 differs"]

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc1": mutate_cc1})
            md_out = os.path.join(d, "out.md")
            json_out = os.path.join(d, "out.json")
            rc = S1.main(["--in", d, "--context", os.path.join(d, "trusted.json"), "--md", md_out, "--json", json_out])
            self.assertEqual(rc, 1)
            self.assertTrue(os.path.isfile(md_out))
            self.assertTrue(os.path.isfile(json_out))
            with open(json_out, encoding="utf-8") as f:
                data = json.load(f)
            self.assertEqual(data["status"], "INVALID_EVIDENCE")
            self.assertTrue(any("determinism" in e for e in data["evidence_errors"]))

    def test_missing_artifact_duplicate_board_and_wrong_provenance_fail_closed(self):
        # 1. Wrong provenance SHA on cc4
        def bad_sha(meta, rows, det, vdir):
            meta["checked_out_sha"] = "9999999999999999999999999999999999999999"

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc4": bad_sha})
            summary, _, rc = S1.summarize(d, EXPECTED)
            self.assertEqual(rc, 1)
            self.assertTrue(any("provenance mismatch on checked_out_sha" in e for e in summary["evidence_errors"]))

        # 2. Duplicate board row on cc0
        def dup_board(meta, rows, det, vdir):
            rows.append(copy.deepcopy(rows[0]))

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc0": dup_board})
            summary, _, rc = S1.summarize(d, EXPECTED)
            self.assertEqual(rc, 1)
            self.assertTrue(any("duplicate bench row" in e for e in summary["evidence_errors"]))

        # 3. Missing profile-nets rows
        def drop_profile(meta, rows, det, vdir):
            for r in rows:
                if r["board"] == "video":
                    r["router"]["phases"][0]["nets"] = []

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc2": drop_profile})
            summary, _, rc = S1.summarize(d, EXPECTED)
            self.assertEqual(rc, 1)
            self.assertTrue(any("missing --profile-nets" in e for e in summary["evidence_errors"]))

        # 4. Connection denominator mismatch
        def bad_denom(meta, rows, det, vdir):
            for r in rows:
                if r["board"] == "video":
                    r["score"]["connections"] = 101

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc3": bad_denom})
            summary, _, rc = S1.summarize(d, EXPECTED)
            self.assertEqual(rc, 1)
            self.assertTrue(any("connection denominator" in e for e in summary["evidence_errors"]))

    def test_contradictory_or_missing_artifacts_preserve_other_boards_in_reports(self):
        for fault in ("native DRC", "signature multiplicity", "missing baseline DRC", "missing SES",
                      "determinism SES", "non-determinism SES", "bad determinism count", "candidate capped", "default capped", "router detail",
                      "pool task", "ordered default", "score", "duplicate profile"):
            with self.subTest(fault=fault), tempfile.TemporaryDirectory() as tmp:
                _write_clean_fixture(tmp)
                label = "default" if fault in ("default capped", "ordered default") else "cc2"
                variant = Path(tmp, "item12-stage1-" + label)
                directory = variant / "stage1-out" / label
                stage = variant / f"stage1-{label}.json"
                rows = json.loads(stage.read_text())
                row = rows[-1] if fault in ("non-determinism SES", "router detail") else rows[0]
                board = row["board"]
                native = directory / (board + ".routed.drc.json")
                if fault in ("native DRC", "signature multiplicity"):
                    violation = {"type": "short", "items": [{"uuid": "x"}]}
                    raw = json.loads(native.read_text())
                    raw["violations"] = [violation, violation]
                    native.write_text(json.dumps(raw))
                    if fault == "signature multiplicity":
                        row["drc"].update(violations=2, violation_types={"short": 2}, signatures=["short|x"] * 2)
                        row["new_violations"] = ["short|x"]
                elif fault == "missing baseline DRC":
                    (directory / (board + ".unrouted.drc.json")).unlink()
                elif fault == "missing SES":
                    (directory / (board + ".ses")).unlink()
                elif fault == "non-determinism SES":
                    (directory / (board + ".ses")).write_bytes(b"(session other)")
                elif fault in ("determinism SES", "bad determinism count"):
                    path = variant / f"determinism-{label}.json"
                    report = json.loads(path.read_text())
                    if fault == "determinism SES":
                        report["rows"][0]["sha256"] = "0" * 64
                    else:
                        del report["rows"][0]["expansions"]
                    path.write_text(json.dumps(report))
                elif fault.endswith("capped"):
                    row["score"].update(routed=99, unconnected=1)
                elif fault == "router detail":
                    del row["router"]["unrouted_details"]
                elif fault == "pool task":
                    row["router"]["phases"][0]["pool_tasks"] = 1
                elif fault == "ordered default":
                    row["router"]["phases"][0]["at_once_nets"] = 16
                elif fault == "duplicate profile":
                    nets = row["router"]["phases"][0]["nets"]
                    nets[1] = list(nets[0])
                else:
                    del row["score"]["connections"]
                stage.write_text(json.dumps(rows))
                (directory / (board + ".route.json")).write_text(json.dumps(row["router"]))
                md, report = Path(tmp, "result.md"), Path(tmp, "result.json")
                rc = S1.main(["--in", tmp, "--context", os.path.join(tmp, "trusted.json"), "--md", str(md), "--json", str(report)])
                result = json.loads(report.read_text(encoding="utf-8"))
                self.assertEqual(rc, 1)
                self.assertEqual(result["status"], "INVALID_EVIDENCE")
                self.assertIn("StickHub", result["results"][label])
                self.assertIn("StickHub", md.read_text(encoding="utf-8"))
                self.assertIn(board, str(result["evidence_errors"]))
                self.assertTrue(all(v["decision"] == "BLOCKED_INVALID_EVIDENCE"
                                    for v in result["candidate_verdicts"].values()))

    def test_same_candidate_vs_default_metric_and_solo_reroute_separation(self):
        # Verify Finding 7 (P2): same-candidate 8w-vs-1w scaling does NOT multiply by R_neg,
        # while candidate-vs-default DOES include R_neg; and default's solo reroutes run
        # sequentially rather than in parallel.
        def scale_cc2(meta, rows, det, vdir):
            for i, r in enumerate(rows):
                if r["board"] == "video":
                    unr = [{"net": "SIG{slash}A", "missing": 1, "reasons": ["boxed in"]}]
                    rows[i] = _make_bench_row("cc2", 2, "video", exp_scale=1.10, unrouted_details=unr)

        def solo_default(meta, rows, det, vdir):
            for i, r in enumerate(rows):
                if r["board"] == "video":
                    unr = [{"net": "SIG{slash}A", "missing": 1, "reasons": ["boxed in"]}]
                    rows[i] = _make_bench_row("default", -1, "video", exp_scale=1.0, unrouted_details=unr, solo_exp=5000)

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc2": scale_cc2, "default": solo_default})
            summary, _, rc = S1.summarize(d, EXPECTED)
            self.assertEqual(rc, 0)
            sv = summary["sensitivity_video"]["cc2"]
            # Same-candidate 8w vs 1w with E_8=8.0, s=3%: 1 / (0.03 + 0.97 / 8.0) = 6.61157...
            self.assertAlmostEqual(sv["same_candidate_8w_vs_1w"]["s3"], 1.0 / (0.03 + 0.97 / 8.0), places=6)
            # Candidate vs default uses R_neg = (35200 / 37000)
            rneg = sv["r_neg_vs_default_raw"]
            self.assertAlmostEqual(sv["candidate_8w_vs_default_1w"]["s3"], 1.0 / (0.03 + rneg * 0.97 / 8.0), places=6)
            # Default had 5000 sequential solo expansions counted separately
            self.assertEqual(summary["results"]["default"]["video"]["solo_exp"], 5000)

    def test_capped_candidate_with_improved_score_cannot_advance(self):
        def opens(n):
            def set_opens(meta, rows, det, vdir):
                row = rows[-1]
                row["score"].update(routed=100 - n, unconnected=n)
                row["drc"].update(unconnected=n, unconnected_nets={"SIG/A": n})
            return set_opens

        def capped(meta, rows, det, vdir):
            opens(2)(meta, rows, det, vdir)
            rows[-1]["drc"].update(unconnected=1, unconnected_nets={"SIG/A": 1})

        with tempfile.TemporaryDirectory() as tmp:
            _write_clean_fixture(tmp, {"default": opens(3), "cc2": capped})
            result, _, rc = S1.summarize(tmp, EXPECTED)
            self.assertEqual(rc, 1)
            self.assertIn("cc2/video: invalid board evidence (incomplete KiCad", str(result["evidence_errors"]))
            self.assertEqual(result["candidate_verdicts"]["cc2"]["decision"], "BLOCKED_INVALID_EVIDENCE")

    def test_off_board_inventory_cannot_explain_an_on_board_gap(self):
        for case, error in (("different_owner", "pad/net inventory"), ("mixed_net", "cannot separate"),
                            ("zero_excluded", "open_not_reported"), ("different_arm", "baseline differs")):
            with self.subTest(case=case), tempfile.TemporaryDirectory() as tmp:
                def alter(meta, rows, det, vdir):
                    row = rows[-1]
                    native_net = "GND" if case in ("different_owner", "different_arm") else "SIG/A"
                    router_net = "GND" if case == "different_arm" else "SIG{slash}A"
                    row["off_board"]["pads"] = [{"pad": "U9-1", "net": native_net}]
                    row["router"]["off_board_pads"] = [{"pad": "U9-1", "net": router_net}]
                    if case != "different_arm":
                        row["router"].update(connections_routed=100, unrouted_nets=[], unrouted_details=[])
                        row["router_exit"] = 0
                    if case == "mixed_net":
                        row["off_board"]["connections"] = row["score"]["off_board"] = 2
                        row["drc"].update(unconnected=3, unconnected_nets={"SIG/A": 3})
                        row["unrouted_baseline"].update(unconnected=102, unconnected_nets={"SIG/A": 102})

                arms = [v for v, _ in S1.VARIANTS] if case == "mixed_net" else ["cc2"]
                _write_clean_fixture(tmp, {arm: alter for arm in arms})
                result, _, rc = S1.summarize(tmp, EXPECTED)
                self.assertEqual(rc, 1)
                self.assertIn(error, str(result["evidence_errors"]))
                self.assertEqual(result["candidate_verdicts"]["cc2"]["decision"], "BLOCKED_INVALID_EVIDENCE")

    def test_independent_review_mutations_and_board_identity(self):
        cases = {"unaccounted open": "open_not_reported", "baseline hides short": "baseline differs",
                 "stale total": "sum of phase expansions", "wrong arm": "bench row label",
                 "wrong board": "native DRC board", "wrong route path": "producer path"}
        for fault, message in cases.items():
            with self.subTest(fault=fault), tempfile.TemporaryDirectory() as tmp:
                _write_clean_fixture(tmp)
                root = Path(tmp)
                arm = root / "item12-stage1-cc2"
                directory = arm / "stage1-out" / "cc2"
                path = arm / "stage1-cc2.json"
                rows = S1.load_json(path)
                video = rows[-1]
                router = video["router"]
                if fault == "unaccounted open":
                    router.update(connections_routed=100, unrouted_nets=[], unrouted_details=[])
                elif fault == "baseline hides short":
                    for key, file in (("drc", "video.routed.drc.json"),
                                      ("unrouted_baseline", "video.unrouted.drc.json")):
                        raw = S1.load_json(directory / file)
                        raw["violations"] = [{"type": "shorting_items", "items": [{"uuid": "a"}, {"uuid": "b"}]}]
                        (directory / file).write_text(json.dumps(raw))
                        video[key].update(violations=1, signatures=["shorting_items|a|b"], violation_types={"shorting_items": 1})
                elif fault == "stale total":
                    for phase in router["phases"]:
                        phase["expansions"] *= 2
                        for net in phase["nets"]:
                            net[phase["net_columns"].index("expansions")] *= 2
                elif fault == "wrong arm":
                    rows = S1.load_json(root / "item12-stage1-cc3" / "stage1-cc3.json")
                elif fault == "wrong board":
                    file = directory / "video.routed.drc.json"
                    raw = S1.load_json(file)
                    raw["source"] = "StickHub.routed.kicad_pcb"
                    file.write_text(json.dumps(raw))
                else:
                    router["input"] = "stage1-out/cc3/video.dsn"
                path.write_text(json.dumps(rows))
                for row in rows:
                    (directory / (row["board"] + ".route.json")).write_text(json.dumps(row["router"]))
                summary, md, rc = S1.summarize(tmp, EXPECTED)
                self.assertEqual(rc, 1)
                self.assertIn(message, str(summary["evidence_errors"]))
                self.assertIn(message, md)
                self.assertEqual(summary["candidate_verdicts"]["cc2"]["decision"], "BLOCKED_INVALID_EVIDENCE")

    def test_provenance_is_required_even_when_all_arms_agree(self):
        with tempfile.TemporaryDirectory() as tmp:
            _write_clean_fixture(tmp)
            paths = list(Path(tmp).glob("*/meta-*.json"))
            originals = [S1.load_json(path) for path in paths]
            for key, value in (("pr_head_sha", None), ("compiler", None), ("kicad_packages_sha", None),
                               ("checked_out_sha", "9" * 40), ("binary_sha256", "0" * 64),
                               ("pr_base_sha", "8" * 40), ("run_id", "888"), ("ref", "refs/pull/100/merge"),
                               ("kicad_version", "10.0.7"), ("boards", {})):
                with self.subTest(key=key):
                    for path, original in zip(paths, originals):
                        altered = original.copy()
                        if value is None:
                            del altered[key]
                        else:
                            altered[key] = value
                        path.write_text(json.dumps(altered))
                    result, _, rc = S1.summarize(tmp, EXPECTED)
                    self.assertEqual(rc, 1)
                    self.assertIn("provenance", str(result["evidence_errors"]))
            for path, original in zip(paths, originals):
                path.write_text(json.dumps(original))
            self.assertEqual(S1.summarize(tmp)[2], 1)
            # Dispatch has an immutable source SHA and ref, and no PR head or base.
            dispatch = dict(EXPECTED, event_name="workflow_dispatch", ref="refs/heads/experiment",
                            pr_head_sha="", pr_base_sha="")
            for path, original in zip(paths, originals):
                path.write_text(json.dumps(dict(original, **dispatch)))
            self.assertEqual(S1.summarize(tmp, dispatch)[2], 0)

    def test_distinct_native_and_router_denominators_and_reported_missing_pin(self):
        def mismatch(meta, rows, det, vdir):
            row = rows[-1]
            row["router"].update(connections=113, connections_routed=113, unrouted_details=[], unrouted_nets=[],
                                 pins_not_found=[{"net": "SIG{slash}A", "pin": "U9-1"}])

        with tempfile.TemporaryDirectory() as tmp:
            _write_clean_fixture(tmp, {label: mismatch for label, _ in S1.VARIANTS})
            result, _, rc = S1.summarize(tmp, EXPECTED)
            self.assertEqual(rc, 0, result["evidence_errors"])
            self.assertEqual(result["candidate_verdicts"]["cc2"]["decision"], "ADVANCE_TO_PC_TIMING")

    def test_hosted_context_binds_validator_checkout_to_the_independent_build(self):
        env = {"STAGE1_SOURCE_SHA": EXPECTED["checked_out_sha"], "STAGE1_BASE_SHA": EXPECTED["pr_base_sha"],
               "GITHUB_EVENT_NAME": "pull_request", "GITHUB_REF": EXPECTED["ref"], "GITHUB_RUN_ID": EXPECTED["run_id"],
               "STAGE1_COMPILER": EXPECTED["compiler"], "STAGE1_BINARY_SHA256": EXPECTED["binary_sha256"],
               "STAGE1_BOARDS_SHA256": EXPECTED["boards_sha256"]}
        with mock.patch.dict(os.environ, env), mock.patch.object(S1.subprocess, "check_output") as checkout:
            checkout.return_value = EXPECTED["checked_out_sha"] + "\n"
            self.assertEqual(S1.hosted_context(), EXPECTED)
            checkout.return_value = "7" * 40
            with self.assertRaisesRegex(ValueError, "summarizer checkout"):
                S1.hosted_context()

    def test_high_work_with_consistent_totals_is_a_scientific_rejection(self):
        def double_work(meta, rows, det, vdir):
            router = rows[-1]["router"]
            router["expansions"] *= 2
            for phase in router["phases"]:
                phase["expansions"] *= 2
                for net in phase["nets"]:
                    net[phase["net_columns"].index("expansions")] *= 2
        with tempfile.TemporaryDirectory() as tmp:
            _write_clean_fixture(tmp, {"cc2": double_work})
            result, _, rc = S1.summarize(tmp, EXPECTED)
            self.assertEqual(rc, 0, result["evidence_errors"])
            verdict = result["candidate_verdicts"]["cc2"]
            self.assertEqual(verdict["decision"], "DO_NOT_ADVANCE")
            self.assertIn("2.0000x", str(verdict["reasons"]))

    def test_stable_baseline_locations_and_multiplicity(self):
        def violation(uuids):
            return {"type": "shorting_items", "items": [
                {"description": "Pad 1 of U1", "pos": {"x": 2, "y": 3}, "uuid": uuids[0]},
                {"description": "Pad 1 of U2", "pos": {"x": 2, "y": 4}, "uuid": uuids[1]}]}
        a, b = violation(["id-a", "id-b"]), violation(["id-c", "id-d"])
        b["items"].reverse()
        self.assertEqual(S1.baseline_violation(a), S1.baseline_violation(b))
        b["items"][0]["pos"]["x"] += 1
        self.assertNotEqual(S1.baseline_violation(a), S1.baseline_violation(b))

    def test_real_saved_video_phase_totals(self):
        report = S1.load_json(Path(ROOT, "bench/profiles/2026-11-22_video-single-thread/video_prof_run.json"))
        self.assertEqual(report["expansions"], 715031871)
        S1.validate_phase_totals(report)
        report["expansions"] -= 1
        with self.assertRaisesRegex(ValueError, "sum of phase expansions"):
            S1.validate_phase_totals(report)

    def test_kicad_capped_unconnected_list_is_detected(self):
        def cap_cc2(meta, rows, det, vdir):
            for r in rows:
                if r["board"] == "video":
                    r["score"]["routed"] = 90  # 10 open, but KiCad unconnected_nets only reports 1
                    r["drc"]["unconnected"] = 1

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc2": cap_cc2})
            summary, _, rc = S1.summarize(d, EXPECTED)
            self.assertEqual(rc, 1)
            self.assertIn("incomplete KiCad", str(summary["evidence_errors"]))

    def test_archived_run_45281795689_reconciles_no_advance_outcome(self):
        # FULL_BASELINES at the screened base 95574227d20cfbbda0810b9f8bbf12538c22bdce.
        # These are the historical KiCad count, router count and expansions.
        control = {
            "pic_programmer": (125, 125, 5311093),
            "StickHub": (224, 231, 6632984),
            "interf_u": (198, 198, 57178706),
            "kit-dev-coldfire-xilinx_5213": (517, 526, 192475837),
            "video": (1347, 1360, 715031871),
        }

        arch = Path(ROOT, "bench/sweeps/2026-11-23_item12-conflict-coloring-design/stage1-45281795689")
        manifest = S1.load_json(arch / "manifest.json")
        ctx = S1.load_json(arch / "run-context.json")
        summary = S1.load_json(arch / "stage1-summary.json")

        self.assertEqual(manifest["stage1_run"]["run_id"], 45281795689)
        self.assertEqual(manifest["head_sha"], ctx["checked_out_sha"])
        self.assertEqual(summary["expected_run"], ctx)
        self.assertEqual(summary["status"], "SCREEN_NO_ADVANCE")
        self.assertEqual(summary["evidence_errors"], [])
        self.assertFalse(manifest["stage1_run"]["pc_qualification_staged"])
        self.assertEqual(manifest["stage1_run"]["shortlisted_arms"], [])

        for rel, rec in manifest["committed_files"].items():
            raw = (arch / rel).read_bytes()
            self.assertEqual(len(raw), rec["bytes"], rel)
            self.assertEqual(hashlib.sha256(raw).hexdigest(), rec["sha256"], rel)

        for board in S1.BOARDS:
            row = summary["results"]["default"][board]
            native, router, expansions = control[board]
            self.assertEqual(row["routed_kicad"], native, board)
            self.assertEqual(row["routed_router"], router, board)
            self.assertEqual(row["tot_exp"], expansions, board)
            self.assertEqual(row["new_drc"], 0, board)

        for label, _ in S1.VARIANTS:
            if label == "default":
                continue
            verdict = summary["candidate_verdicts"][label]
            self.assertEqual(verdict["decision"], "DO_NOT_ADVANCE", label)
            self.assertEqual(manifest["arm_decisions"][label]["decision"], "DO_NOT_ADVANCE", label)
            self.assertEqual(manifest["arm_decisions"][label]["new_drc_all_boards"], 0, label)
            self.assertTrue(verdict["reasons"], label)


if __name__ == "__main__":
    unittest.main()
