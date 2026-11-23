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
        "unrouted_baseline": {"violations": 0, "signatures": [], "violation_types": {},
                              "unconnected": 0, "unconnected_nets": {}},
        "drc": {
            "violations": len(new_violations),
            "violation_types": {},
            "signatures": list(new_violations),
            "unconnected": open_cnt,
            "unconnected_nets": unconnected_nets,
            "report": f"{board}.drc.json",
        },
        "new_violations": new_violations,
        "score": {"routed": routed, "connections": conns, "unconnected": open_cnt, "percent": round(100.0 * routed / conns, 1), "off_board": 0},
        "off_board": {"connections": 0, "pads": [], "router_agrees": True},
        "class_width_issues": [],
        "open_not_reported": [],
        "router": rep,
    }


def _write_clean_fixture(root, overrides=None):
    """Write a complete, valid 6-variant producer-shaped Stage 1 artifact directory."""
    overrides = overrides or {}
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
            "checked_out_sha": "1111111111111111111111111111111111111111",
            "pr_head_sha": "2222222222222222222222222222222222222222",
            "pr_base_sha": "3333333333333333333333333333333333333333",
            "event_name": "pull_request",
            "ref": "refs/pull/99/merge",
            "kicad_version": "10.0.8",
            "kicad_packages_sha": "ae141b87213936c3b8d472889a5ad0f48c2a652a",
            "compiler": "g++ (Ubuntu 13.3.0) 13.3.0",
            "matched_options": list(opts),
            "determinism_options": list(opts),
            "boards": copy.deepcopy(boards_meta),
            "session_sha256": {b: hashlib.sha256(f"(session {b})".encode()).hexdigest() for b in S1.BOARDS},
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
                    "sha256": hashlib.sha256(f"(session {b})".encode()).hexdigest(),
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
            (directory / (board + ".ses")).write_bytes(f"(session {board})".encode())
            for key, suffix in (("unrouted_baseline", ".unrouted.drc.json"), ("drc", ".routed.drc.json")):
                drc = r[key]
                native = {"violations": [{"type": sig.split("|")[0], "items": [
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
            summary, md, rc = S1.summarize(d)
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
            summary, md, rc = S1.summarize(d)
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
            summary, _, rc = S1.summarize(d)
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
            rc = S1.main(["--in", d, "--md", md_out, "--json", json_out])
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
            summary, _, rc = S1.summarize(d)
            self.assertEqual(rc, 1)
            self.assertTrue(any("provenance mismatch on checked_out_sha" in e for e in summary["evidence_errors"]))

        # 2. Duplicate board row on cc0
        def dup_board(meta, rows, det, vdir):
            rows.append(copy.deepcopy(rows[0]))

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc0": dup_board})
            summary, _, rc = S1.summarize(d)
            self.assertEqual(rc, 1)
            self.assertTrue(any("duplicate bench row" in e for e in summary["evidence_errors"]))

        # 3. Missing profile-nets rows
        def drop_profile(meta, rows, det, vdir):
            for r in rows:
                if r["board"] == "video":
                    r["router"]["phases"][0]["nets"] = []

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc2": drop_profile})
            summary, _, rc = S1.summarize(d)
            self.assertEqual(rc, 1)
            self.assertTrue(any("missing --profile-nets" in e for e in summary["evidence_errors"]))

        # 4. Connection denominator mismatch
        def bad_denom(meta, rows, det, vdir):
            for r in rows:
                if r["board"] == "video":
                    r["score"]["connections"] = 101

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc3": bad_denom})
            summary, _, rc = S1.summarize(d)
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
                rc = S1.main(["--in", tmp, "--md", str(md), "--json", str(report)])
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
            summary, _, rc = S1.summarize(d)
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
            result, _, rc = S1.summarize(tmp)
            self.assertEqual(rc, 1)
            self.assertIn("cc2/video: invalid board evidence (incomplete KiCad", str(result["evidence_errors"]))
            self.assertEqual(result["candidate_verdicts"]["cc2"]["decision"], "BLOCKED_INVALID_EVIDENCE")

    def test_kicad_capped_unconnected_list_is_detected(self):
        def cap_cc2(meta, rows, det, vdir):
            for r in rows:
                if r["board"] == "video":
                    r["score"]["routed"] = 90  # 10 open, but KiCad unconnected_nets only reports 1
                    r["drc"]["unconnected"] = 1

        with tempfile.TemporaryDirectory() as d:
            _write_clean_fixture(d, overrides={"cc2": cap_cc2})
            summary, _, rc = S1.summarize(d)
            self.assertEqual(rc, 1)
            self.assertIn("incomplete KiCad", str(summary["evidence_errors"]))


if __name__ == "__main__":
    unittest.main()
