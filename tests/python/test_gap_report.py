# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
from collections import Counter
import contextlib
import io
import json
import os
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
    def test_glasgow_transition_after_ses_import(self):
        tests = os.environ.get("KR_TESTS")
        try:
            import pcbnew
        except ImportError:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                raise
            self.skipTest("This test needs KiCad Python.")
        if not tests:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("The live test needs KR_TESTS.")
            self.skipTest("This test needs KR_TESTS.")

        # KiCad reverses the Y axis when it imports a session.
        with tempfile.TemporaryDirectory() as tmp:
            board_path = Path(tmp) / "bend.kicad_pcb"
            board_path.write_text("""(kicad_pcb (version 20211014) (generator pcbnew)
              (layers (0 "F.Cu" signal) (1 "In1.Cu" signal) (2 "In2.Cu" signal) (31 "B.Cu" signal)
                      (36 "B.SilkS" user "B.Silkscreen") (37 "F.SilkS" user "F.Silkscreen"))
              (net 0 "") (net 1 "+3V3")
              (footprint "U1" (layer "B.Cu") (at 3 -5)
                (fp_text reference "U1" (at 0 1) (layer "B.SilkS"))
                (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "B.Cu") (net 1 "+3V3")))
              (footprint "U2" (layer "F.Cu") (at 7 -4)
                (fp_text reference "U2" (at 0 1) (layer "F.SilkS"))
                (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "+3V3"))))
""", encoding="utf-8")
            gaps.rt.run_hidden([str(Path(tests).resolve()), "[.glasgow_ses]"], cwd=tmp, check=True)
            for case, joined in (("missing", False), ("through", True), ("blind", False)):
                with self.subTest(case=case):
                    board = pcbnew.LoadBoard(str(board_path))
                    self.assertTrue(pcbnew.ImportSpecctraSES(board, str(Path(tmp) / (case + ".ses"))))
                    board.BuildConnectivity()
                    graph = board.GetConnectivity()
                    pads = {p.GetParentFootprint().GetReference(): p for p in board.GetPads()}
                    self.assertEqual(set(pads), {"U1", "U2"})
                    peers = {p.m_Uuid.AsString() for p in graph.GetConnectedItems(pads["U1"])}
                    self.assertEqual(pads["U2"].m_Uuid.AsString() in peers, joined)
                    self.assertEqual(graph.GetUnconnectedCount(False), 0 if joined else 1)
                    vias = [t for t in board.GetTracks() if t.GetClass() == "PCB_VIA"
                            and t.GetPosition().y == -5_000_000]
                    self.assertEqual(len(vias), 0 if case == "missing" else 1)
                    for via in vias:
                        self.assertTrue(via.IsOnLayer(pcbnew.In2_Cu))
                        self.assertEqual(via.IsOnLayer(pcbnew.B_Cu), joined)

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


class KrtClassification(unittest.TestCase):
    def test_group_of_precedence_and_all_causes(self):
        self.assertIsNone(gaps.group_of("off-board", stripped_pour_net=False))
        self.assertIsNone(gaps.group_of("off-board", stripped_pour_net=True))
        # Cap/timeout takes precedence over stripped pour status.
        self.assertEqual(gaps.group_of("limit", stripped_pour_net=False), "cap_timeout")
        self.assertEqual(gaps.group_of("limit", stripped_pour_net=True), "cap_timeout")
        # Stripped pour separates pour nets from signal nets while preserving underlying cause.
        for cause in ("no-terminal", "boxed-in", "fine-pitch", "congestion", "no-blocker",
                      "reverse-only", "reader", "indeterminate"):
            self.assertEqual(gaps.group_of(cause, stripped_pour_net=True), "stripped_pour", cause)
        for cause in ("no-terminal", "boxed-in", "fine-pitch"):
            self.assertEqual(gaps.group_of(cause, stripped_pour_net=False), "pad_access", cause)
        for cause in ("congestion", "no-blocker", "reverse-only"):
            self.assertEqual(gaps.group_of(cause, stripped_pour_net=False), "congestion", cause)
        for cause in ("reader", "indeterminate"):
            self.assertEqual(gaps.group_of(cause, stripped_pour_net=False), "other", cause)

    def test_dsn_pin_positions_front_back_rotation_quotes_and_errors(self):
        dsn = """(pcb "demo.dsn"
          (parser (string_quote "))
          (resolution um 10)
          (library
            (image "PKG_A"
              (pin PS1 (rotate 90) 2 1000 2000)
              (pin PS1 "2@1" -1000 0)
              (pin PS1 bad x y)
            )
          )
          (placement
            (component "PKG_A"
              (place U1 10000 -20000 front 90)
              (place U2 5000 -5000 back 180)
              (place "U3" bad y front 0)
            )
          )
        )"""
        pos = gaps.dsn_pin_positions(dsn)
        # U1 front rot=90: (1000, 2000) -> (-2000, 1000) + (10000, -20000) = (8000, -19000) um -> (8.0, 19.0) mm
        self.assertAlmostEqual(pos[("U1", "2")][0], 8.0, places=5)
        self.assertAlmostEqual(pos[("U1", "2")][1], 19.0, places=5)
        # U1 pin 2@1: (-1000, 0) rot 90 -> (0, -1000) + (10000, -20000) = (10000, -21000) um -> (10.0, 21.0) mm
        self.assertAlmostEqual(pos[("U1", "2@1")][0], 10.0, places=5)
        self.assertAlmostEqual(pos[("U1", "2@1")][1], 21.0, places=5)
        # U2 back rot=180: mirror_x first (1000, 2000) -> (-1000, 2000), rot 180 -> (1000, -2000) + (5000, -5000)
        self.assertAlmostEqual(pos[("U2", "2")][0], 6.0, places=5)
        self.assertAlmostEqual(pos[("U2", "2")][1], 7.0, places=5)
        # (unit mm) overrides (resolution um 10)
        dsn_mm = dsn.replace("(resolution um 10)", "(resolution um 10)(unit mm)")
        pos_mm = gaps.dsn_pin_positions(dsn_mm)
        self.assertAlmostEqual(pos_mm[("U1", "2")][0], 8000.0, places=3)
        # Pin suffix quoting edge cases in _dsn_sexpr_parse
        parsed = gaps._dsn_sexpr_parse('(pins "TA-1"-"2@1" "TA-1"-3 U1-"4@1" "TA-1"-"unclosed\nnext)')
        self.assertEqual(parsed[0][1], "TA-1-2@1")
        self.assertEqual(parsed[0][2], "TA-1-3")
        self.assertEqual(parsed[0][3], "U1-4@1")
        self.assertEqual(parsed[0][4], 'TA-1-"unclosed')
        # Malformed or incomplete DSN returns {}
        self.assertEqual(gaps.dsn_pin_positions(""), {})
        self.assertEqual(gaps.dsn_pin_positions("(pcb (library) (placement"), {})
        self.assertEqual(gaps.dsn_pin_positions("(pcb ) ) (library) (placement)"), {})
        self.assertEqual(gaps.dsn_pin_positions('(pcb "unterminated (library) (placement)'), {})

    def test_pad_evidence_disambiguates_duplicate_pad_numbers_using_dsn(self):
        class FakePt:
            def __init__(self, x_mm, y_mm):
                self.x = int(round(x_mm * 1e6))
                self.y = int(round(y_mm * 1e6))

        class FakeUuid:
            def __init__(self, s):
                self._s = s
            def AsString(self):
                return self._s

        class FakeLayerSet:
            def CuStack(self):
                return [0]

        class FakePad:
            def __init__(self, uid, num, net, x_mm, y_mm):
                self.m_Uuid = FakeUuid(uid)
                self._num = num
                self._net = net
                self._pos = FakePt(x_mm, y_mm)
            def GetLayerSet(self):
                return FakeLayerSet()
            def GetNetname(self):
                return self._net
            def GetNumber(self):
                return self._num
            def GetPosition(self):
                return self._pos
            def GetAttribute(self):
                return 0  # not SMD -> fine_pitch returns False

        class FakePart:
            def __init__(self, ref, pads):
                self._ref = ref
                self._pads = pads
            def GetReference(self):
                return self._ref
            def Pads(self):
                return self._pads

        class FakeBoard:
            def __init__(self, parts):
                self._parts = parts
            def GetFootprints(self):
                return self._parts

        class FakePcbnew:
            PAD_ATTRIB_SMD = 1

        # SW1 has two pads numbered "2" on USER_BUTTON; SW2 has duplicate pads not in DSN.
        board = FakeBoard([
            FakePart("SW1", [FakePad("u1", "2", "BTN", 10.0, 20.0), FakePad("u2", "2", "BTN", 14.0, 20.0)]),
            FakePart("SW2", [FakePad("u3", "1", "N2", 30.0, 40.0), FakePad("u4", "1", "N2", 32.0, 40.0)]),
        ])
        dsn = """(pcb "x" (unit um)
          (library (image "SW" (pin P 2 0 0) (pin P "2@1" 4000 0)))
          (placement (component "SW" (place SW1 10000 -20000 front 0))))"""
        report = {"unrouted_details": [
            {"net": "BTN", "explain": [{"pad": "SW1-2", "kind": "static"}, {"pad": "SW1-2@1", "kind": "static"}]},
            {"net": "N2", "explain": [{"pad": "SW2-1", "kind": "static"}]},
        ]}
        with patch.object(gaps.rt, "off_board_pads", return_value=[]):
            pads, tight, off = gaps.pad_evidence(FakePcbnew, board, report, 600000, dsn=dsn)
        self.assertEqual(off, [])
        self.assertEqual(pads["u1"], (("BTN", "SW1-2"), False))
        self.assertEqual(pads["u2"], (("BTN", "SW1-2@1"), False))
        self.assertEqual(tight[("BTN", "SW1-2")], False)
        self.assertEqual(tight[("BTN", "SW1-2@1")], False)
        # Unresolved duplicate pads stay collided (tight -> None) so geometry is never guessed.
        self.assertIsNone(tight[("N2", "SW2-1")])

    def test_source_pour_nets_and_find_source_boards(self):
        pcb_v9 = '(kicad_pcb (layers (0 "F.Cu" signal)) (zone (net 1) (net_name "GND")) (zone (net 0) (keepout (tracks not_allowed))))'
        pcb_v10 = '(kicad_pcb (layers (0 "F.Cu" signal)) (zone (net "A{slash}PWR")))'
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "board_a.kicad_pcb").write_text(pcb_v9, encoding="utf-8")
            sub = root / "sub"
            sub.mkdir()
            (sub / "board_b.kicad_pcb").write_text(pcb_v10, encoding="utf-8")
            self.assertEqual(gaps.source_pour_nets(root / "board_a.kicad_pcb"), {"GND"})
            self.assertEqual(gaps.source_pour_nets(sub / "board_b.kicad_pcb"), {"A/PWR"})
            found = gaps.find_source_boards(root)
            self.assertEqual(set(found), {"board_a", "board_b"})
            self.assertEqual(found["board_b"], sub / "board_b.kicad_pcb")

    def test_stripped_pour_flag_and_group_preserve_physical_cause(self):
        report = dict(
            unrouted_nets=["GND", "SIG"],
            unrouted_details=[
                dict(net="GND", missing=2, explain=[dict(pad="U1-1", kind="static"), explain("U1-2", 3)]),
                dict(net="SIG", missing=2, explain=[dict(pad="U2-1", kind="no terminal"), explain("U2-2", 2)]),
            ],
        )
        pads = {
            "p1": (("GND", "U1-1"), False), "p2": (("GND", "U1-2"), False),
            "p3": (("SIG", "U2-1"), False), "p4": (("SIG", "U2-2"), False),
        }
        items = [edge("GND", "p1"), edge("GND", "p2"), edge("SIG", "p3"), edge("SIG", "p4")]
        tight = {("GND", "U1-2"): False, ("SIG", "U2-2"): False}
        res = gaps.reconcile(report, items, pads, tight, 4, 4, stripped_pour_nets={"GND"})
        self.assertEqual(res["stripped_pour_nets"], ["GND"])
        # Underlying physical causes are preserved in `counts`.
        self.assertEqual(res["counts"], {"boxed-in": 1, "congestion": 2, "no-terminal": 1})
        self.assertEqual(res["counts_by_stripped_pour"], {
            "stripped_pour": {"boxed-in": 1, "congestion": 1},
            "other": {"no-terminal": 1, "congestion": 1},
        })
        self.assertEqual(res["groups"], {
            "stripped_pour": 2, "pad_access": 1, "congestion": 1, "cap_timeout": 0, "other": 0,
        })
        self.assertTrue(res["connections"][0]["stripped_pour_net"])
        self.assertEqual(res["connections"][0]["group"], "stripped_pour")
        self.assertFalse(res["connections"][2]["stripped_pour_net"])
        self.assertEqual(res["connections"][2]["group"], "pad_access")
        s = gaps.summary(res)
        self.assertEqual(s["gap_groups"], res["groups"])
        self.assertEqual(s["gap_stripped_pours"], ["GND"])

    def test_both_endpoints_resolution_only_when_exclusive_and_agreeing(self):
        # Net A: both endpoints have no-terminal, exclusive to one edge -> resolved ("both endpoints")
        # Net B: both endpoints have congestion with same blocker count (1) -> resolved and counted
        # Net C: endpoints disagree (static vs no-terminal) -> stays ambiguous
        # Net D: shared endpoint across two edges -> stays ambiguous
        # Net E: both endpoints indeterminate -> stays ambiguous
        report = dict(unrouted_details=[
            dict(net="A", missing=1, explain=[dict(pad="U1-1", kind="no terminal"), dict(pad="U2-1", kind="no terminal")]),
            dict(net="B", missing=1, explain=[explain("U1-2", 2), explain("U2-2", 4)]),
            dict(net="C", missing=1, explain=[dict(pad="U1-3", kind="static"), dict(pad="U2-3", kind="no terminal")]),
            dict(net="D", missing=2, explain=[dict(pad="U1-4", kind="static"), dict(pad="U2-4", kind="static")]),
            dict(net="E", missing=1, explain=[dict(pad="U1-5", kind="plane fan-out"), dict(pad="U2-5", kind="plane fan-out")]),
        ])
        pads = {
            "a1": (("A", "U1-1"), False), "a2": (("A", "U2-1"), False),
            "b1": (("B", "U1-2"), False), "b2": (("B", "U2-2"), False),
            "c1": (("C", "U1-3"), False), "c2": (("C", "U2-3"), False),
            "d1": (("D", "U1-4"), False), "d2": (("D", "U2-4"), False),
            "e1": (("E", "U1-5"), False), "e2": (("E", "U2-5"), False),
        }
        items = [
            edge("A", "a1", "a2"),
            edge("B", "b1", "b2"),
            edge("C", "c1", "c2"),
            edge("D", "d1", "d2"),
            edge("D", "d1", "d2"),
            edge("E", "e1", "e2"),
        ]
        tight = {("B", "U1-2"): False, ("B", "U2-2"): False}
        res = gaps.reconcile(report, items, pads, tight, 6, 6)
        self.assertEqual((res["connections"][0]["cause"], res["connections"][0]["match"]), ("no-terminal", "both endpoints"))
        self.assertEqual((res["connections"][1]["cause"], res["connections"][1]["match"]), ("congestion", "both endpoints"))
        self.assertEqual(res["congestion_by_blockers"], {"1": 1})
        self.assertEqual((res["connections"][2]["cause"], res["connections"][2]["match"]), ("indeterminate", "ambiguous"))
        self.assertEqual((res["connections"][3]["cause"], res["connections"][3]["match"]), ("indeterminate", "ambiguous"))
        self.assertEqual((res["connections"][5]["cause"], res["connections"][5]["match"]), ("indeterminate", "ambiguous"))

    def test_stopped_early_and_timeout_handling_in_reconcile_and_from_timeout(self):
        # stopped_early promotes unmatched / KiCad-only / unlisted-by-DRC rows to limit, but leaves pour/matched alone.
        report = dict(stopped_early=True, unrouted_nets=["N"], unrouted_details=[
            dict(net="N", missing=1, explain=[dict(pad="U1-1", kind="static")]),
        ])
        pads = {"p1": (("N", "U1-1"), False)}
        items = [edge("N", "p1"), edge("N", "other"), edge("K", "x"), edge("GND", "y")]
        res = gaps.reconcile(report, items, pads, {}, 5, 5, pour_nets={"GND"})
        self.assertTrue(res["stopped_early"])
        self.assertEqual([r["cause"] for r in res["connections"]],
                         ["boxed-in", "limit", "limit", "indeterminate", "limit"])
        self.assertEqual([r["match"] for r in res["connections"]],
                         ["endpoint", "stopped early", "stopped early", "left to the pour", "stopped early"])
        self.assertEqual(gaps.summary(res)["gap_stopped_early"], True)

        # Hard timeout with no session: uses bench_row score, then unrouted_baseline, then unknown.
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            t_score = gaps.from_timeout(folder, "B1",
                                        bench_row={"timed_out": True, "score": {"unconnected": 7, "off_board": 2}},
                                        stripped_pour_nets={"GND"})
            self.assertEqual(t_score["counts"], {"limit": 7})
            self.assertEqual(t_score["groups"]["cap_timeout"], 7)
            self.assertEqual(t_score["excluded_connections"], 2)
            self.assertTrue(t_score["timed_out"])
            self.assertTrue(t_score["missing_session"])
            self.assertEqual(gaps.summary(t_score)["gap_timed_out"], True)

            t_base = gaps.from_timeout(folder, "B2",
                                       bench_row={"error": "timeout", "unrouted_baseline": {"unconnected": 4}})
            self.assertEqual(t_base["counts"], {"limit": 4})
            self.assertEqual(t_base["kicad_on_board_open"], 4)

            # Fallback to stripped .kicad_pcb via rt.connection_counts when bench_row has no counts.
            (folder / "B3.kicad_pcb").write_text("(kicad_pcb)", encoding="utf-8")
            with patch.object(gaps.rt, "connection_counts", return_value={"unconnected": 3, "unconnected_all": 5}):
                t_strip = gaps.from_timeout(folder, "B3", bench_row={"timed_out": True})
            self.assertEqual((t_strip["kicad_on_board_open"], t_strip["excluded_connections"]), (3, 2))
            self.assertEqual(t_strip["counts"], {"limit": 3})

            # Unknown open count when nothing is available, or when KiCad cut its list short.
            for baseline in ({}, {"unrouted_baseline": {"unconnected": None, "unconnected_truncated": True}}):
                t_unk = gaps.from_timeout(folder, "B4", bench_row=dict(baseline, timed_out=True))
                self.assertTrue(t_unk["open_count_unknown"])
                self.assertIsNone(t_unk["kicad_on_board_open"])
                self.assertEqual(t_unk["groups"]["cap_timeout"], 0)

            # Corrupt .route.json on a timed-out board falls back cleanly to from_timeout.
            (folder / "B5.route.json").write_text("{truncated", encoding="utf-8")
            (folder / "B5.routed.drc.json").write_text("{}", encoding="utf-8")
            (folder / "B5.routed.kicad_pcb").write_text("(kicad_pcb)", encoding="utf-8")
            with patch.object(gaps, "from_timeout", return_value=t_base) as ft:
                got = gaps.from_artifacts(folder, "B5", bench_row={"timed_out": True,
                                                                   "manifest": {"pours": {"nets": ["GND"]}}})
            self.assertEqual(got, t_base)
            ft.assert_called_once()
            self.assertEqual(ft.call_args.kwargs["stripped_pour_nets"], {"GND"})

            # Partial session on timeout: .routed.kicad_pcb and .routed.drc.json present without .route.json.
            (folder / "B6.routed.kicad_pcb").write_text("(kicad_pcb)", encoding="utf-8")
            (folder / "B6.routed.drc.json").write_text(json.dumps({"unconnected_items": [edge("GND", "p1")]}),
                                                       encoding="utf-8")
            class FakePcb:
                @staticmethod
                def LoadBoard(_p):
                    return object()
            with patch.object(gaps.rt, "_pcbnew", return_value=FakePcb), \
                 patch.object(gaps, "pad_evidence", return_value=({"p1": (("GND", "U1-1"), False)}, {}, [])), \
                 patch.object(gaps.rt, "count_without_off_board",
                              return_value={"unconnected_all": 1, "unconnected": 1, "excluded_by_net": {}}):
                t_part = gaps.from_timeout(folder, "B6", bench_row={"timed_out": True}, stripped_pour_nets={"GND"})
            self.assertEqual(t_part["counts"], {"limit": 1})
            self.assertEqual(t_part["groups"]["cap_timeout"], 1)
            self.assertTrue(t_part["connections"][0]["stripped_pour_net"])
            self.assertEqual(t_part["connections"][0]["match"], "harness timeout")

            # Corrupt stripped .kicad_pcb falls back cleanly to unrouted_baseline.
            (folder / "B7.kicad_pcb").write_text("(kicad_pcb", encoding="utf-8")
            with patch.object(gaps.rt, "connection_counts", side_effect=AttributeError("NoneType")):
                t_bad_strip = gaps.from_timeout(folder, "B7", bench_row={"timed_out": True,
                                                                         "unrouted_baseline": {"unconnected": 2}})
            self.assertEqual(t_bad_strip["counts"], {"limit": 2})

            # from_artifacts resolves stripped_pour_nets from source_board and subtracts kept pours on refill.
            src_pcb = folder / "B8_src.kicad_pcb"
            src_pcb.write_text('(kicad_pcb (layers (0 "F.Cu" signal)) (zone (net "GND")) (zone (net "+3V3")))',
                               encoding="utf-8")
            (folder / "B8.route.json").write_text(json.dumps({
                "unrouted_nets": ["+3V3"],
                "unrouted_details": [{"net": "+3V3", "missing": 1, "explain": [{"pad": "U1-1", "kind": "static"}]}],
            }), encoding="utf-8")
            (folder / "B8.routed.drc.json").write_text(json.dumps({"unconnected_items": [edge("+3V3", "p1")]}),
                                                       encoding="utf-8")
            (folder / "B8.routed.kicad_pcb").write_text("(kicad_pcb)", encoding="utf-8")
            (folder / "B8.dsn").write_text("(unit um)(structure (rule (width 200) (clearance 200)))", encoding="utf-8")
            class FakeZone:
                def GetIsRuleArea(self):
                    return False
                def GetNetname(self):
                    return "GND"
            class FakeBoardWithZone:
                def Zones(self):
                    return [FakeZone()]
            class FakeFiller:
                def __init__(self, _b):
                    pass
                def Fill(self, _z):
                    pass
            class FakePcbRefill:
                ZONE_FILLER = FakeFiller
                @staticmethod
                def LoadBoard(_p):
                    return FakeBoardWithZone()
            with patch.object(gaps.rt, "_pcbnew", return_value=FakePcbRefill), \
                 patch.object(gaps, "pad_evidence", return_value=({"p1": (("+3V3", "U1-1"), False)}, {}, [])), \
                 patch.object(gaps.rt, "count_without_off_board",
                              return_value={"unconnected_all": 1, "unconnected": 1, "excluded_by_net": {}}):
                art = gaps.from_artifacts(folder, "B8", refill=True, source_board=src_pcb)
            # GND was kept on refill; +3V3 remains stripped.
            self.assertEqual(art["stripped_pour_nets"], ["+3V3"])
            self.assertEqual(art["groups"]["stripped_pour"], 1)
            self.assertEqual(art["counts"], {"boxed-in": 1})

    def test_suite_summary_grouped_table_and_extended_cli(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            src_dir = folder / "corpus"
            src_dir.mkdir()
            (src_dir / "A.kicad_pcb").write_text('(kicad_pcb (layers (0 "F.Cu" signal)) (zone (net "GND")))', encoding="utf-8")
            extra_dir = folder / "extra"
            extra_dir.mkdir()
            extra_src = extra_dir / "B.kicad_pcb"
            extra_src.write_text('(kicad_pcb (layers (0 "F.Cu" signal)))', encoding="utf-8")
            (folder / "A.route.json").write_text("{}", encoding="utf-8")
            bench_rows = [
                {"board": "A", "score": {"routed": 8, "connections": 10, "unconnected": 2}, "new_violations": []},
                {"board": "B", "timed_out": True, "error": "timeout", "unrouted_baseline": {"unconnected": 3}},
                {"board": "C", "score": {"routed": 5, "connections": 5, "unconnected": 0}, "new_violations": []},
            ]
            bench_json = folder / "bench.json"
            bench_json.write_text(json.dumps(bench_rows), encoding="utf-8")
            detail_a = dict(
                counts={"boxed-in": 1, "congestion": 1},
                counts_by_stripped_pour={"stripped_pour": {"boxed-in": 1}, "other": {"congestion": 1}},
                groups={"stripped_pour": 1, "pad_access": 0, "congestion": 1, "cap_timeout": 0, "other": 0},
                stripped_pour_nets=["GND"], timed_out=False, stopped_early=False,
                congestion_by_blockers={"2": 1}, kicad_on_board_open=2, excluded_connections=0,
            )
            detail_b = gaps.from_timeout(folder, "B", bench_row=bench_rows[1])
            detail_c = dict(
                counts={}, counts_by_stripped_pour={"stripped_pour": {}, "other": {}},
                groups={"stripped_pour": 0, "pad_access": 0, "congestion": 0, "cap_timeout": 0, "other": 0},
                stripped_pour_nets=[], timed_out=False, stopped_early=False,
                congestion_by_blockers={}, kicad_on_board_open=0, excluded_connections=0,
            )
            summary_path = folder / "summary.json"
            json_path = folder / "gaps.json"
            with patch.object(gaps, "from_artifacts", side_effect=[detail_a, detail_b, detail_c]) as inspect, \
                 contextlib.redirect_stdout(io.StringIO()) as out:
                code = gaps.main([
                    str(folder), "--boards", str(src_dir), "--source-board", str(extra_src),
                    "--bench-json", str(bench_json), "--grouped",
                    "--json", str(json_path), "--summary-json", str(summary_path),
                ])
            self.assertEqual(code, 0)
            self.assertEqual(inspect.call_count, 3)
            self.assertEqual(inspect.call_args_list[0].kwargs["source_board"], src_dir / "A.kicad_pcb")
            self.assertEqual(inspect.call_args_list[1].kwargs["source_board"], extra_src)
            summ = json.loads(summary_path.read_text(encoding="utf-8"))
            self.assertEqual(summ["totals"]["boards"], 3)
            self.assertEqual(summ["totals"]["complete_boards"], 1)
            self.assertEqual(summ["totals"]["timed_out_boards"], 1)
            self.assertEqual(summ["totals"]["open"], 5)
            self.assertEqual(summ["totals"]["groups"], {
                "stripped_pour": 1, "pad_access": 0, "congestion": 1, "cap_timeout": 3, "other": 0,
            })
            rendered = out.getvalue()
            self.assertIn("| A | 8/10 | 2 | 1 | 0 (0/0/0) | 1 (1/0/0) | 0 | 0 (0/0) | 0/0 |", rendered)
            self.assertIn("| B |  | 3 | 0 | 0 (0/0/0) | 0 (0/0/0) | 3 | 0 (0/0) | 0/0 |", rendered)
            self.assertIn("| **total** | **13/15** | 5 | 1 | 0 (0/0/0) | 1 (1/0/0) | 3 | 0 (0/0) | 0/0 |", rendered)
            # Also verify error row and unknown-open formatting in grouped_table.
            err_summ = gaps.suite_summary({"E": {"error": "boom"}, "U": gaps.from_timeout(folder, "U", {"timed_out": True})})
            err_md = gaps.grouped_table(err_summ)
            self.assertIn("| E | error |", err_md)
            self.assertIn("| U | ? |", err_md)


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


class BareBoardObstacles(unittest.TestCase):
    def test_bare_board_summary_table_and_item227_comparison(self):
        rep_a = {
            "unrouted_details": [
                {
                    "net": "/SCL",
                    "missing": 1,
                    "explain": [
                        {
                            "pad": "U30-H9",
                            "kind": "static",
                            "x_mm": 10.0,
                            "y_mm": -5.0,
                            "scoped_core": {
                                "status": "bare_board_no_path",
                                "bare_board_proven": True,
                                "bare_board_obstacles": [
                                    {"class": "same_part_pad", "id": "U30-H8", "ref": "U30"},
                                    {"class": "other_part_pad", "id": "C21-1", "ref": "C21"},
                                ],
                            },
                        }
                    ],
                },
                {
                    "net": "+3V3",
                    "missing": 1,
                    "explain": [
                        {
                            "pad": "U30-F8",
                            "kind": "static",
                            "x_mm": 11.0,
                            "y_mm": -6.0,
                            "scoped_core": {
                                "status": "bare_board_no_path",
                                "bare_board_proven": True,
                                "bare_board_obstacles": [
                                    {"class": "keepout", "id": "ko#1"},
                                ],
                            },
                        }
                    ],
                },
            ]
        }
        rep_b = {"unrouted_details": []}
        summ = gaps.bare_board_summary({"glasgow_revC": rep_a, "empty_board": rep_b})
        self.assertEqual(summ["totals"]["proofs"], 2)
        self.assertEqual(summ["totals"]["with_obstacles"], 2)
        self.assertEqual(summ["totals"]["missing_obstacles"], 0)
        self.assertEqual(summ["totals"]["by_class"]["same_part_pad"], 1)
        self.assertEqual(summ["totals"]["by_class"]["other_part_pad"], 1)
        self.assertEqual(summ["totals"]["by_class"]["keepout"], 1)
        self.assertEqual(summ["totals"]["by_class"]["via_rule"], 0)
        self.assertEqual(summ["totals"]["combinations"], {
            "keepout": 1,
            "other_part_pad+same_part_pad": 1,
        })

        md = gaps.bare_board_table(summ, nonzero_only=True)
        self.assertIn("| glasgow_revC | 2 | 1 | 1 | 1 | 0 | 0 | 0 | 0 |", md)
        self.assertNotIn("empty_board", md)
        self.assertIn("| **total** | **2** | **1** | **1** | **1** | **0** | **0** | **0** | **0** |", md)

        entries = gaps.bare_board_proofs_from_report("glasgow_revC", rep_a)
        ledger = [
            {
                "board": "glasgow_revC",
                "edge": "1",
                "net": "/SCL",
                "cause": "boxed-in",
                "ends": "Pad H9 [/SCL] of U30 on F.Cu <-> Track [/SCL] on B.Cu, length 1.0 mm",
                "result": "path",
                "classes": "off-grid|narrow-track|small-via",
            },
            {
                "board": "glasgow_revC",
                "edge": "2",
                "net": "+3V3",
                "cause": "boxed-in",
                "ends": "Pad F8 [+3V3] of U30 on F.Cu <-> Pad 1 [+3V3] of C23 on B.Cu",
                "result": "not joined on designer board",
                "classes": "",
            },
        ]
        cmp = gaps.compare_bare_board_with_item227(entries, ledger)
        self.assertEqual(cmp["total_proofs"], 2)
        self.assertEqual(cmp["matched_proofs"], 2)
        self.assertEqual(cmp["unmatched_proofs"], 0)
        self.assertEqual(cmp["with_designer_path"], 1)
        self.assertEqual(cmp["without_designer_path"], 1)
        self.assertEqual(cmp["by_obstacle_class"]["same_part_pad"]["designer_classes"], {
            "narrow-track": 1, "off-grid": 1, "small-via": 1,
        })
        self.assertEqual(cmp["by_obstacle_class"]["keepout"]["no_path_results"], {
            "not joined on designer board": 1,
        })

        # Verify reconcile() propagates bare_board_proven and bare_board_proofs.
        pads = {"u1": (("/SCL", "U30-H9"), False), "u2": (("+3V3", "U30-F8"), False)}
        items = [edge("/SCL", "u1"), edge("+3V3", "u2")]
        rec = gaps.reconcile(rep_a, items, pads, {}, 2, 2)
        self.assertEqual(rec["bare_board_proofs"]["proofs"], 2)
        self.assertTrue(rec["connections"][0]["bare_board_proven"])
        self.assertEqual(len(rec["connections"][0]["bare_board_obstacles"]), 2)


if __name__ == "__main__":
    unittest.main()
