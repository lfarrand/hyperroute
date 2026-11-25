# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
from collections import Counter
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import bench_history as history
import bench
import gap_report as gaps


def explain(pad, forward=0, reverse=0):
    return dict(pad=pad, kind="blocked by other nets", conflict_cells=forward, reverse_cells=reverse,
                blockers=[dict(net="B", cells=forward, reverse_cells=reverse)] if forward or reverse else [])


def edge(net, *pads):
    return {"items": [{"uuid": p, "description": f"Pad [{net}]"} for p in pads]}


class GapReport(unittest.TestCase):
    def test_one_edge_per_cause_and_both_directions(self):
        reasons = [explain("A"), explain("B", reverse=3), dict(pad="C", kind="static"),
                   explain("D", 2), explain("E", 1), dict(pad="F", kind="not checked (time limit)"),
                   dict(pad="G", kind="no terminal"), dict(pad="H", kind="plane fan-out")]
        report = dict(unrouted_nets=["N", "Q"], pins_not_found=[dict(net="N", pin="I")],
                      unrouted_details=[dict(net="N", explain=reasons, missing=8),
                                        dict(net="Q", explain=[explain("X")], missing=1)])
        pads = {p: (("N", p), p == "J") for p in "ABCDEFGHIJ"}
        items = [edge("N", p) for p in pads] + [edge("K", "track")]
        result = gaps.reconcile(report, items, pads, {("N", "D"): True, ("N", "E"): False}, 11, 10)
        self.assertEqual(result["counts"], dict.fromkeys(
            ["no-blocker", "reverse-only", "boxed-in", "fine-pitch", "congestion", "limit",
             "no-terminal", "reader", "off-board"], 1) | {"indeterminate": 2})
        self.assertEqual(result["congestion_by_blockers"], {"1": 1})
        self.assertEqual(result["connections"][3]["how"], "inferred")
        self.assertEqual(result["connections"][-1]["match"], "KiCad only")
        self.assertEqual(result["router_only_explanations"], [8])
        self.assertEqual(result["net_count_differences"]["Q"], dict(drc_listed=0, kicad_comparable=0, router_missing=1))
        self.assertEqual(result["excluded_connections"], 1)

    def test_assignment_uses_both_ends_without_reusing_an_explanation(self):
        self.assertEqual(gaps.unique_pairs({0: {0, 1}, 1: {0}, 2: {2}}), {0: 1, 1: 0, 2: 2})
        self.assertEqual(gaps.unique_pairs({0: {0, 1}, 1: {0, 1}, 2: {2}}), {2: 2})
        self.assertEqual(gaps.unique_pairs({0: {0}, 1: {0}, 2: set()}), {})

    def test_missing_fields_are_unknown_and_drc_truncation_is_explicit(self):
        for field in ("conflict_cells", "reverse_cells", "blockers"):
            e = explain("A")
            del e[field]
            self.assertEqual(gaps.classify(e), ("indeterminate", "unknown"))
        self.assertEqual(gaps.classify(explain("B", 1)), ("indeterminate", "unknown"))
        report = dict(unrouted_details=[dict(net="R", explain=[explain("B")], missing=1)])
        result = gaps.reconcile(report, [edge("N", "X")], {}, {}, 3, 3)
        self.assertEqual(result["counts"], {"indeterminate": 3})
        self.assertEqual([r["match"] for r in result["connections"]], ["unmatched"] + ["unlisted by DRC"] * 2)
        self.assertEqual(result["unmatched_explanations"], [0])
        self.assertEqual(result["router_only_explanations"], [])
        self.assertIsNone(result["router_open"])

    def test_mixed_duplicate_pad_names_do_not_transfer_off_board_status_or_cause(self):
        report = dict(unrouted_details=[dict(net="A{slash}B", explain=[explain("U-1")])])
        pads = {"on": (("A/B", "U-1"), False), "off": (("A/B", "U-1"), True)}
        result = gaps.reconcile(report, [edge("A/B", "on"), edge("A/B", "off")], pads, {}, 2, 1)
        self.assertEqual(result["counts"], {"indeterminate": 1, "off-board": 1})
        self.assertEqual(result["excluded_explanations"], [])

    def test_reader_warning_needs_a_unique_endpoint_even_on_an_unlisted_net(self):
        pads = {"a": (("N", "TA-101-1"), False)}
        report = dict(warnings=["net N: pin TA-101-1 not found"], unrouted_nets=[], unrouted_details=None)
        result = gaps.reconcile(report, [edge("N", "a"), edge("N", "other")], pads, {}, 2, 2)
        self.assertEqual(result["counts"], {"reader": 1, "indeterminate": 1})
        ambiguous = gaps.reconcile(report, [edge("N", "a"), edge("N", "a")], pads, {}, 2, 2)
        self.assertEqual(ambiguous["counts"], {"indeterminate": 2})

    def test_an_unlisted_pour_net_is_recognised_without_assigning_a_cause(self):
        result = gaps.reconcile({"unrouted_nets": []}, [edge("GND", "via")], {}, {}, 1, 1, {"GND"})
        row, = result["connections"]
        self.assertEqual((row["match"], row["cause"]), ("left to the pour", "indeterminate"))

    def test_native_count_with_an_off_board_ratsnest_vertex_and_a_truncated_sibling(self):
        try:
            import pcbnew
        except ImportError:
            self.skipTest("requires KiCad's Python")
        from test_off_board import make_board
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            pcb = make_board(str(folder / "bridge.routed.kicad_pcb"), [
                ("A", "N", 105, 115, "smd"), ("X", "N", 115, 115, "smd"), ("B", "N", 125, 115, "smd")])
            board = pcbnew.LoadBoard(pcb)
            ids = {pad.GetParentFootprint().GetReference(): pad.m_Uuid.AsString() for pad in board.GetPads()}
            items = [edge("N", ids["A"], ids["X"]), edge("N", ids["X"], ids["B"])]
            report = dict(connections_off_board=1, unrouted_details=[dict(net="N", missing=1)])
            for name in ["bridge", "truncated"]:
                (folder / (name + ".route.json")).write_text(json.dumps(report))
                (folder / (name + ".routed.drc.json")).write_text(json.dumps(dict(unconnected_items=items)))
                (folder / (name + ".dsn")).write_text("(unit um)(structure (rule (width 250) (clearance 200)))")
            (folder / "truncated.routed.kicad_pcb").write_text("(kicad_pcb")
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                code = gaps.main([tmp, "--json", str(folder / "report.json")])
            self.assertEqual(code, 1)
            result = json.loads((folder / "report.json").read_text())
            self.assertIn("truncated.routed.kicad_pcb", result["truncated"]["error"])
            r = result["bridge"]
            self.assertEqual(r["counts"], {"off-board": 2})
            self.assertEqual((r["kicad_on_board_open"], r["excluded_connections"]), (1, 1))
            self.assertEqual(r["net_count_differences"], {})
            self.assertEqual([e["net"] for e in r["additional_on_board_connections"]], ["N"])
            self.assertIn("indeterminate 1 after excluding pads", gaps.table([dict(board="bridge", **gaps.summary(r))]))
            self.assertEqual(r["changed_ratsnest"]["N"], dict(kicad_on_board_open=1, drc_off_board_edges=2,
                                                              excluded_connections=1))

    def test_run_labels_and_synthetic_board_in_success_and_error_rows(self):
        rows = [dict(board="A", synthetic=True, label="run|1", gap_counts={}, gap_excluded=0),
                dict(board="A", synthetic=True, label="run2", gap_error="missing report")]
        lines = gaps.table(rows).splitlines()
        self.assertEqual(lines[2], r"| A (synthetic) | none | 0 | 0 | run\|1 |")
        self.assertEqual(lines[3], "| A (synthetic) | evidence unavailable | unknown | unknown | run2 |")

    def test_incomplete_saved_run_keeps_completed_boards_and_signals_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            (directory / "A.route.json").touch()
            (directory / "B.dsn").touch()
            complete = dict(counts={}, excluded_connections=0, congestion_by_blockers={})
            with patch.object(gaps, "from_artifacts", side_effect=[complete, FileNotFoundError("B.dsn")]), \
                 contextlib.redirect_stdout(io.StringIO()) as out, contextlib.redirect_stderr(io.StringIO()):
                code = gaps.main([tmp, "--json", str(directory / "rows.json")])
            self.assertEqual(code, 1)
            self.assertIn("| A | none | 0 | 0 |", out.getvalue())
            self.assertIn("| B | evidence unavailable | unknown | unknown |", out.getvalue())
            self.assertEqual(json.loads((directory / "rows.json").read_text())["B"], {"error": "B.dsn"})

    def test_structure_rule_uses_export_units_not_resolution_or_class_width(self):
        self.assertEqual(gaps.track_space("(unit um)(resolution um 10)(structure (rule (width 12.5) (clearance 11)))"
                                          "(placement)(rule (width 800) (clearance 1))"), 34500)
        self.assertIsNone(gaps.track_space("(unit mil)(structure (rule (width 1) (clearance 2)))"))
        self.assertIsNone(gaps.track_space("(unit um)(structure)(placement)(rule (width 1) (clearance 2))"))

    def test_geometry_of_the_two_stickhub_pads_with_the_same_obstruction(self):
        try:
            import pcbnew
        except ImportError:
            self.skipTest("requires KiCad's Python")
        demo = next((p for p in bench.demo_boards() if Path(p).stem == "StickHub"), None)
        if not demo:
            self.skipTest("requires the StickHub demo")
        report = {"unrouted_details": [dict(net="+1V8", explain=[explain("U1-28"), explain("C13-1")])]}
        with tempfile.TemporaryDirectory() as folder:
            _, dsn = gaps.rt.prepare(demo, folder)
            board = pcbnew.LoadBoard(demo)
            _, tight, off = gaps.pad_evidence(pcbnew, board, report, gaps.track_space(Path(dsn).read_text()))
        self.assertEqual(tight, {("+1V8", "U1-28"): True, ("+1V8", "C13-1"): False})
        self.assertEqual(off, [])

    def test_record_roundtrip_mixed_historical_optional_fields_and_cli(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            (directory / "A.route.json").touch()
            output = directory / "detail.json"
            detail = dict(counts={"off-board": 4}, excluded_connections=3, congestion_by_blockers={})
            with patch.object(gaps, "from_artifacts", return_value=detail) as inspect, contextlib.redirect_stdout(io.StringIO()) as out:
                gaps.main([tmp, "--refill", "--json", str(output)])
            inspect.assert_called_once_with(directory, "A", True)
            self.assertEqual(json.loads(output.read_text()), {"A": detail})
            self.assertIn("| A | none | 4 | 3 |", out.getvalue())
            sc = dict(routed=1, connections=1)
            rows = [dict(board="A", score=sc, gap_counts={}, gap_excluded=0), dict(board="B", score=sc)]
            raw = directory / "run.json"
            raw.write_text(json.dumps(rows))
            dest = history.record(raw, "test", "abc", history=tmp, series="pc", machine="test", kicad="10")
            saved = json.loads(Path(dest).read_text())
            a, b = saved["routers"]["hyperroute"]
            self.assertEqual(a["gap_counts"], {})
            self.assertNotIn("gap_counts", b)
            section = "\n".join(history.version_block(saved, ["A", "B"], {}))
            self.assertIn("| A | 1/1 | none | 0 / 0 |", section)
            self.assertIn("| B | 1/1 | unknown | unknown |", section)


class HistoricalSweep(unittest.TestCase):
    def test_original_default_explanations_against_saved_geometry_and_kicad_counts(self):
        # The archived causes files retain per-pad geometry, including for reverse-only paths.
        # Use those inputs, never the old class label, to reproduce the two published groupings.
        sweep = ROOT / "bench/sweeps/2026-11-22_completeness-gaps"
        cold = "kit-dev-coldfire-xilinx_5213"
        multi = "multichannel_mixer-unrouted"
        old = {r["board"]: r for name in ["default_7boards", "default_video"]
               for r in json.loads((sweep / f"runs/{name}.json").read_text()) if "score" in r}
        self.assertEqual(len(old), 8)
        expected = {"video": (71, 29, 10, 1), cold: (10, 6, 1, 0), "interf_u": (0, 0, 0, 2),
                    "StickHub": (1, 0, 0, 1)}
        for board, counts in expected.items():
            causes = json.loads((sweep / f"causes/{board}.causes.json").read_text())
            raw = json.loads((sweep / f"runs/default_{board}.route.json").read_text())
            geo = {(r["net"], r["pad"]): r for r in causes["pads"]}
            ordered, folded = Counter(), Counter()
            for n in raw["unrouted_details"]:
                for e in n["explain"]:
                    info = geo[n["net"], e["pad"]]
                    tight = info["smd"] and not info["track_fits_between"]
                    cause, _ = gaps.classify(e, tight)
                    ordered[cause] += 1
                    folded[("fine-pitch" if tight else "congestion") if cause == "reverse-only" else cause] += 1
            self.assertEqual(tuple(ordered[k] for k in ("fine-pitch", "reverse-only", "no-blocker", "congestion")),
                             counts, board)
            self.assertEqual(folded, causes["pads_not_joined_by_class"], board)
            extra = causes["kicad_open_on_nets_the_router_does_not_list"]
            self.assertEqual(sum(ordered.values()) + len(extra), old[board]["score"]["unconnected"])
            if board == cold:
                self.assertEqual(extra[0]["nets"], ["Net-(BDM_PORT101-P22-Pad26)"])
                self.assertIn("of TA-101", extra[0]["items"][1])
        off = next(r for r in json.loads((sweep / "offboard_pads.json").read_text()) if r["board"].startswith(multi))
        self.assertEqual(len(off["wholly_outside"]), 44)
        outside = {p["ref"] + "-" + p["pad"] for p in off["wholly_outside"]}
        raw = json.loads((sweep / f"runs/default_{multi}.route.json").read_text())
        unjoined = {e["pad"] for n in raw["unrouted_details"] for e in n["explain"]}
        self.assertEqual(unjoined, outside)
        self.assertEqual(old[multi]["score"]["unconnected"], 40)
        self.assertEqual(sum(r["score"]["unconnected"] for r in old.values()), 173)


if __name__ == "__main__":
    unittest.main()
